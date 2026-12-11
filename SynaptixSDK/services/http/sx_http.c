/**
 * @file sx_http.c
 * @brief See sx_http.h. State machine: one vendor call sequence per service() pass.
 *
 * Vendor facts this code depends on (read in w6x_net.c, NOT verified on hardware):
 *   - W6X_Net_Close() does nothing on a socket whose Connect failed: the handle stays allocated, so it
 *     is kept and used again (only 6 handles exist). Setsockopt(TCP_NODELAY) succeeds only on such a handle.
 *   - W6X_Net_Recv() waits about 100 ms when there is no data (SO_RCVTIMEO = 100).
 *   - Resolve / Connect / Send block until the module answers; the engine is pumped meanwhile, and
 *     TimeoutSec is checked between the calls, it cannot cut one short.
 */
#include "sx_http.h"

#include <stdio.h>
#include <string.h>

#include "plc_http.h"
#include "splc_log.h"
#include "w6x_api.h"

static const char *TAG = "SXHTTP";

/* Millisecond tick (the host test defines its own). */
#ifndef SX_HTTP_TICK
extern uint32_t HAL_GetTick(void);
#define SX_HTTP_TICK()  HAL_GetTick()
#endif

#define HOST_MAX        127U
#define TX_MAX          1280U   /* request line + Host + fixed headers + 256 B headers + 512 B body */
#define STATUS_NEED     12U     /* "HTTP/1.1 200" */
#define RECV_WAIT_MS    100

typedef enum { H_IDLE = 0, H_RESOLVE, H_CONNECT, H_SEND, H_RECV, H_CLOSING } state_t;

static state_t  s_state = H_IDLE;
static uint8_t  s_slot;
static uint16_t s_req_id;
static uint32_t s_t0_ms, s_limit_ms;
static char     s_host[HOST_MAX + 1U];
static uint16_t s_port;
static uint8_t  s_ip[4];
static char     s_tx[TX_MAX];
static uint16_t s_tx_len, s_tx_sent;
static char     s_rx[32];
static uint16_t s_rx_len;
static int32_t  s_sock = -1;     /* kept between requests while it never connected */
static bool     s_connected;

/* Engine context, may run nested inside a vendor call of service(): copies and returns. */
static int on_request(const splc_http_request_t *r, void *ctx)
{
    (void)ctx;
    if (s_state != H_IDLE || r->use_tls || strncmp(r->url, "http://", 7) != 0) {
        return -1;
    }
    const char  *host = r->url + 7;
    const size_t auth = strcspn(host, "/?");           /* "host[:port]" */
    const char  *path = host + auth;
    size_t       hlen = strcspn(host, ":/?");
    uint32_t     port = 80U;
    if (hlen == 0U || hlen > HOST_MAX) {
        return -1;
    }
    if (hlen < auth) {
        port = 0U;
        for (size_t i = hlen + 1U; i < auth; i++) {
            if (host[i] < '0' || host[i] > '9' || port > 65535U) {
                return -1;
            }
            port = port * 10U + (uint32_t)(host[i] - '0');
        }
    }
    if (port == 0U || port > 65535U) {
        return -1;
    }
    const int n = snprintf(s_tx, sizeof(s_tx),
                           "%s %s%s HTTP/1.1\r\nHost: %.*s\r\nConnection: close\r\nContent-Length: %u\r\n%s\r\n",
                           (r->method == 2U) ? "PUT" : "POST", (*path == '/') ? "" : "/", path,
                           (int)auth, host, (unsigned)r->body_len, r->headers);
    if (n < 0 || (size_t)n + r->body_len > sizeof(s_tx)) {
        return -1;
    }
    memcpy(&s_tx[n], r->body, r->body_len);
    memcpy(s_host, host, hlen);
    s_host[hlen] = '\0';
    s_port     = (uint16_t)port;
    s_tx_len   = (uint16_t)((size_t)n + r->body_len);
    s_tx_sent  = 0U;
    s_rx_len   = 0U;
    s_slot     = r->slot;
    s_req_id   = r->req_id;
    s_t0_ms    = SX_HTTP_TICK();
    s_limit_ms = (uint32_t)r->timeout_sec * 1000U;
    s_state    = H_RESOLVE;
    return 0;
}

/* The ONLY way out of a request. */
static void finish(uint16_t status, bool error, const char *why)
{
    const uint8_t  slot = s_slot;
    const uint16_t id   = s_req_id;
    s_state = H_CLOSING;                   /* Close() pumps the engine: refuse a new request until it returns */
    if (s_connected) {
        (void)W6X_Net_Close(s_sock);
        s_sock      = -1;
        s_connected = false;
    }
    s_state = H_IDLE;
    log_debug(TAG, "slot %u: %s, status %u, %u ms", (unsigned)slot, why, (unsigned)status,
              (unsigned)(SX_HTTP_TICK() - s_t0_ms));
    splc_http_complete(slot, id, status, error);
}

static bool is_ipv4_literal(const char *h)
{
    return h[strspn(h, "0123456789.")] == '\0';
}

static void step_resolve(void)
{
    if (is_ipv4_literal(s_host)) {
        uint32_t a = 0U;
        if (W6X_Net_Inet_pton(AF_INET, s_host, &a) != 1) {
            finish(0U, true, "bad address");
            return;
        }
        memcpy(s_ip, &a, sizeof(s_ip));
    } else if (W6X_Net_ResolveHostAddress(s_host, s_ip) != W6X_STATUS_OK) {
        finish(0U, true, "DNS failed");
        return;
    }
    s_state = H_CONNECT;
}

static void step_connect(void)
{
    int32_t one = 1;
    if (s_sock < 0 || W6X_Net_Setsockopt(s_sock, SOL_SOCKET, TCP_NODELAY, &one, sizeof(one)) != 0) {
        s_sock = W6X_Net_Socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s_sock < 0) {
            finish(0U, true, "no free socket");
            return;
        }
    }
    int32_t wait = RECV_WAIT_MS;
    (void)W6X_Net_Setsockopt(s_sock, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port   = PP_HTONS(s_port);
    memcpy(&addr.sin_addr.s_addr, s_ip, sizeof(s_ip));
    if (W6X_Net_Connect(s_sock, (const struct sockaddr *)&addr, (socklen_t)sizeof(addr)) != 0) {
        finish(0U, true, "connect failed");
        return;
    }
    s_connected = true;
    s_state     = H_SEND;
}

static void step_send(void)
{
    const ssize_t n = W6X_Net_Send(s_sock, &s_tx[s_tx_sent], (size_t)(s_tx_len - s_tx_sent), 0);
    if (n == -2) {
        return;                            /* module busy: next pass */
    }
    if (n <= 0) {
        finish(0U, true, "send failed");
        return;
    }
    s_tx_sent = (uint16_t)(s_tx_sent + (uint16_t)n);
    if (s_tx_sent >= s_tx_len) {
        s_state = H_RECV;
    }
}

static void step_recv(void)
{
    const ssize_t n = W6X_Net_Recv(s_sock, &s_rx[s_rx_len], sizeof(s_rx) - s_rx_len, 0);
    if (n == 0 || n == -2) {
        return;                            /* nothing yet */
    }
    if (n < 0) {
        finish(0U, true, "closed without a status");
        return;
    }
    s_rx_len = (uint16_t)(s_rx_len + (uint16_t)n);
    if (s_rx_len < STATUS_NEED) {
        return;
    }
    const char *d = &s_rx[9];
    if (memcmp(s_rx, "HTTP/1.", 7) != 0 || s_rx[8] != ' ' || d[0] < '1' || d[0] > '9' ||
        d[1] < '0' || d[1] > '9' || d[2] < '0' || d[2] > '9') {
        finish(0U, true, "not an HTTP answer");
        return;
    }
    finish((uint16_t)((d[0] - '0') * 100 + (d[1] - '0') * 10 + (d[2] - '0')), false, "done");
}

void sx_http_service(uint32_t now_ms, bool link_up)
{
    if (s_state == H_IDLE || s_state == H_CLOSING) {
        return;
    }
    if (!link_up) {
        finish(0U, true, "Wi-Fi down");
        return;
    }
    /* s_t0_ms can be newer than now_ms (request accepted during an earlier call of the same pass). */
    if ((int32_t)(now_ms - s_t0_ms) >= (int32_t)s_limit_ms) {
        finish(0U, true, "timeout");
        return;
    }
    switch (s_state) {
    case H_RESOLVE: step_resolve(); break;
    case H_CONNECT: step_connect(); break;
    case H_SEND:    step_send();    break;
    case H_RECV:    step_recv();    break;
    default:        break;
    }
}

void sx_http_init(void)
{
    if (!splc_http_register(on_request, NULL)) {
        log_error(TAG, "splc_http_register failed");
    }
}