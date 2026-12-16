/**
 * @file sx_tcp.c
 * @brief See sx_tcp.h. Per slot: WAIT -> RESOLVE -> CONNECT -> (REGISTER) -> OPEN.
 *
 * Vendor facts used (read in w6x_net.c / w61_at_net.c, NOT verified on hardware):
 *   - Resolve / Connect / Send / Close block until the module answers (bounds below); the engine is pumped
 *     meanwhile, so the send hook and a COMMIT may run nested inside any of them.
 *   - Close() does nothing on a socket whose Connect failed: the handle is kept and used again.
 *     Setsockopt(TCP_NODELAY) succeeds only on such a handle. A failed Close() leaves it stuck: dropped.
 *   - Recv() waits about 100 ms when there is no data, and returns < 0 once the peer is gone.
 *   - Send() may take fewer bytes than asked.
 */
#include "sx_tcp.h"

#include <string.h>

#include "plc_tcp_client.h"
#include "splc_log.h"
#include "w6x_api.h"

static const char *TAG = "SXTCP";

#ifndef SX_TCP_TICK
extern uint32_t HAL_GetTick(void);
#define SX_TCP_TICK()  HAL_GetTick()
#endif

#define SLOTS            2U
_Static_assert(SLOTS == SPLC_TCP_BLOCKS, "one context per TCP block");

#define CONNECT_LIMIT_MS 25000U   /* one whole attempt: resolve + connect + registration */
#define RESOLVE_MAX_MS   20000U   /* vendor bound of each command: not started with less time left */
#define CONNECT_MAX_MS   15000U   /* TCP options 2 s + receive buffer 2 s + CIPSTART 11 s */
#define SEND_MAX_MS       6000U
#define RECV_POLL_MS      1000U   /* how often an open link is read (peer close, incoming bytes dropped) */
#define RECV_WAIT_MS       100

typedef enum { T_OFF = 0, T_WAIT, T_RESOLVE, T_CONNECT, T_REGISTER, T_OPEN } state_t;
typedef enum { TX_NONE = 0, TX_REG, TX_DATA, TX_HEARTBEAT } tx_t;

typedef struct {
    splc_tcp_config_t cfg;
    state_t  state;
    bool     connected;          /* s_sock is connected: it must be closed before anything else */
    bool     closing;            /* config changed: close first */
    bool     force;              /* delay 0: reconnect once after a config change dropped an open link */
    int32_t  sock;               /* -1 = none; kept while it never connected */
    uint8_t  ip[4];
    uint32_t t0_ms;              /* start of the attempt */
    uint32_t wait_ms;            /* start of the reconnect delay */
    bool     due;                /* delay > 0: connect without waiting */
    uint32_t poll_ms, beat_ms;
    tx_t     tx;                 /* what is being sent now */
    uint16_t tx_off;
    bool     has_data;
    uint16_t data_len, req_id;
    char     data[SPLC_TCP_TEMPLATE_CHARS];
} slot_t;

static slot_t   s_slot[SLOTS];
static uint32_t s_gen;
static bool     s_gen_valid;
static unsigned s_next;          /* round robin: the slot served first */

/* The running block of slot k is no longer the one this context works with. */
static bool stale(unsigned k)
{
    if (splc_tcp_generation() == s_gen) { return false; }
    splc_tcp_config_t now;
    memset(&now, 0, sizeof(now));
    const bool on = splc_tcp_get((uint8_t)k, &now);
    return !on || memcmp(&now, &s_slot[k].cfg, sizeof(now)) != 0;
}

/* Engine context, may run nested inside a vendor call: copies and returns. */
static int on_send(const splc_tcp_send_t *r, void *ctx)
{
    (void)ctx;
    if (r->slot >= SLOTS) { return -1; }
    slot_t *c = &s_slot[r->slot];
    if (c->state != T_OPEN || c->closing || c->has_data || r->len == 0U || r->len > sizeof(c->data) ||
        stale(r->slot)) {
        return -1;
    }
    memcpy(c->data, r->data, r->len);
    c->data_len = (uint16_t)r->len;
    c->req_id   = r->req_id;
    c->has_data = true;
    return 0;
}

static void end_data(unsigned k, bool ok)
{
    slot_t *c = &s_slot[k];
    if (c->has_data) {
        c->has_data = false;
        splc_tcp_complete((uint8_t)k, c->req_id, ok);
    }
}

/* The link is over: report it now. No vendor call here, the Close() is the next pass's command. */
static void drop_link(unsigned k)
{
    slot_t *c = &s_slot[k];
    c->closing = c->connected;
    c->tx      = TX_NONE;
    if (c->state != T_OFF) { c->state = T_WAIT; }
    splc_tcp_set_connected((uint8_t)k, false);
    end_data(k, false);
}

static void close_link(unsigned k)
{
    slot_t *c = &s_slot[k];
    c->closing   = false;
    c->connected = false;
    (void)W6X_Net_Close(c->sock);        /* also when it fails: the handle is not used again */
    c->sock = -1;
}

/* An attempt or an open link failed. */
static void fail(unsigned k, const char *why)
{
    slot_t *c = &s_slot[k];
    (void)why;                           /* a build may compile the log out */
    log_debug(TAG, "slot %u: %s", k, why);
    drop_link(k);
    c->wait_ms = SX_TCP_TICK();
    c->due     = false;
    if (c->cfg.reconnect_delay_sec == 0U && splc_tcp_generation() == s_gen) {
        (void)splc_tcp_take_wake((uint8_t)k);   /* ticks during the attempt do not queue another one */
    }
}

static bool time_left(unsigned k, uint32_t need_ms)
{
    const uint32_t used = SX_TCP_TICK() - s_slot[k].t0_ms;
    if (used + need_ms <= CONNECT_LIMIT_MS) { return true; }
    fail(k, "attempt out of time");
    return false;
}

static void opened(unsigned k)
{
    slot_t *c = &s_slot[k];
    if (stale(k)) { return; }            /* the next pass reloads and closes */
    c->state   = T_OPEN;
    c->tx      = TX_NONE;
    c->poll_ms = c->beat_ms = SX_TCP_TICK();
    splc_tcp_set_connected((uint8_t)k, true);
    log_debug(TAG, "slot %u: open", k);
}

static void reload(void)
{
    const uint32_t gen = splc_tcp_generation();
    if (s_gen_valid && gen == s_gen) { return; }
    s_gen       = gen;
    s_gen_valid = true;
    for (unsigned k = 0U; k < SLOTS; k++) {
        slot_t *c = &s_slot[k];
        splc_tcp_config_t now;
        memset(&now, 0, sizeof(now));
        const bool on = splc_tcp_get((uint8_t)k, &now);
        if (on == (c->state != T_OFF) && memcmp(&now, &c->cfg, sizeof(now)) == 0) {
            continue;                    /* e.g. only the template changed: the link stays */
        }
        const bool was_open = (c->state == T_OPEN);
        c->cfg     = now;
        c->state   = on ? T_WAIT : T_OFF;
        c->closing = c->connected;
        c->due     = true;
        c->force   = on && was_open && now.reconnect_delay_sec == 0U &&
                     (now.registration || now.heartbeat_interval_sec != 0U);
        c->tx      = TX_NONE;
        splc_tcp_set_connected((uint8_t)k, false);
        end_data(k, false);
    }
}

static bool is_ipv4_literal(const char *h) { return h[strspn(h, "0123456789.")] == '\0'; }

/* true when a blocking vendor command was (or may have been) issued. */
static bool step_wait(unsigned k)
{
    slot_t *c = &s_slot[k];
    const uint32_t delay = (uint32_t)c->cfg.reconnect_delay_sec * 1000U;
    bool go = splc_tcp_take_wake((uint8_t)k) || c->force;
    if (delay != 0U) {
        go = go || c->due || (uint32_t)(SX_TCP_TICK() - c->wait_ms) >= delay;
    }
    if (go) {
        c->force = false;
        c->due   = false;
        c->t0_ms = SX_TCP_TICK();
        c->state = T_RESOLVE;
    }
    return false;
}

static bool step_resolve(unsigned k)
{
    slot_t *c = &s_slot[k];
    if (is_ipv4_literal(c->cfg.remote_host)) {
        uint32_t a = 0U;
        if (W6X_Net_Inet_pton(AF_INET, c->cfg.remote_host, &a) != 1) {
            fail(k, "bad address");
            return false;
        }
        memcpy(c->ip, &a, sizeof(c->ip));
        c->state = T_CONNECT;
        return false;
    }
    if (!time_left(k, RESOLVE_MAX_MS)) { return false; }
    if (W6X_Net_ResolveHostAddress(c->cfg.remote_host, c->ip) != W6X_STATUS_OK) {
        fail(k, "DNS failed");
    } else if (c->state == T_RESOLVE) {
        c->state = T_CONNECT;
    }
    return true;
}

static bool step_connect(unsigned k)
{
    slot_t *c = &s_slot[k];
    if (!time_left(k, CONNECT_MAX_MS)) { return false; }
    int32_t one = 1;
    if (c->sock < 0 || W6X_Net_Setsockopt(c->sock, SOL_SOCKET, TCP_NODELAY, &one, sizeof(one)) != 0) {
        c->sock = W6X_Net_Socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (c->sock < 0) {
            fail(k, "no free socket");
            return false;
        }
    }
    int32_t wait = RECV_WAIT_MS;
    (void)W6X_Net_Setsockopt(c->sock, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port   = PP_HTONS(c->cfg.remote_port);
    memcpy(&addr.sin_addr.s_addr, c->ip, sizeof(c->ip));
    if (W6X_Net_Connect(c->sock, (const struct sockaddr *)&addr, (socklen_t)sizeof(addr)) != 0) {
        fail(k, "connect failed");
        return true;
    }
    c->connected = true;
    if (c->cfg.registration) {
        c->state  = T_REGISTER;
        c->tx     = TX_REG;
        c->tx_off = 0U;
    } else {
        opened(k);
    }
    return true;
}

/* One Send() of the current item. */
static void step_send(unsigned k)
{
    slot_t *c = &s_slot[k];
    const char *p;
    size_t len;
    if (c->tx == TX_REG)        { p = c->cfg.registration_payload; len = strlen(p); }
    else if (c->tx == TX_DATA)  { p = c->data;                     len = c->data_len; }
    else                        { p = c->cfg.heartbeat_payload;    len = strlen(p); }
    const ssize_t n = W6X_Net_Send(c->sock, p + c->tx_off, len - c->tx_off, 0);
    if (n == -2) { return; }             /* module busy: next pass */
    if (n <= 0) {
        fail(k, "send failed");
        return;
    }
    c->tx_off = (uint16_t)(c->tx_off + (uint16_t)n);
    if (c->tx_off < len) { return; }
    const tx_t done = c->tx;
    c->tx = TX_NONE;
    if (done == TX_REG) {
        opened(k);
    } else if (done == TX_DATA) {
        end_data(k, true);
    }
}

static bool step_open(unsigned k)
{
    slot_t *c = &s_slot[k];
    const uint32_t now  = SX_TCP_TICK();
    const uint32_t beat = (uint32_t)c->cfg.heartbeat_interval_sec * 1000U;
    if (c->tx == TX_NONE) {
        if (c->has_data) {
            c->tx     = TX_DATA;
            c->tx_off = 0U;
        } else if (beat != 0U && (uint32_t)(now - c->beat_ms) >= beat) {
            c->tx      = TX_HEARTBEAT;
            c->tx_off  = 0U;
            c->beat_ms = now;
        }
    }
    if (c->tx != TX_NONE) {
        step_send(k);
        return true;
    }
    if ((uint32_t)(now - c->poll_ms) < RECV_POLL_MS) { return false; }
    c->poll_ms = now;
    char drop[64];
    const ssize_t n = W6X_Net_Recv(c->sock, drop, sizeof(drop), 0);
    if (n < 0 && n != -2) { fail(k, "closed by the peer"); }
    return true;
}

void sx_tcp_service(uint32_t now_ms, bool link_up)
{
    (void)now_ms;                        /* commands block: the tick is read again before each use */
    reload();
    for (unsigned i = 0U; i < SLOTS; i++) {
        const unsigned k = (s_next + i) % SLOTS;
        slot_t *c = &s_slot[k];
        bool used = false;
        if (c->closing) {
            close_link(k);               /* before anything else on this slot */
            used = true;
        } else if (c->state == T_OFF) {
            continue;
        } else if (!link_up) {           /* a pending wake stays in the library until the link is back */
            if (c->state != T_WAIT) {
                drop_link(k);
                c->due = true;
            }
        } else {
            switch (c->state) {
            case T_WAIT:     used = step_wait(k);    break;
            case T_RESOLVE:  used = step_resolve(k); break;
            case T_CONNECT:  used = step_connect(k); break;
            case T_REGISTER: if (time_left(k, SEND_MAX_MS)) { step_send(k); used = true; } break;
            case T_OPEN:     used = step_open(k);    break;
            default:         break;
            }
        }
        if (used) {
            s_next = (k + 1U) % SLOTS;
            return;
        }
    }
}

void sx_tcp_init(void)
{
    memset(s_slot, 0, sizeof(s_slot));
    for (unsigned k = 0U; k < SLOTS; k++) { s_slot[k].sock = -1; }
    s_gen_valid = false;
    s_next      = 0U;
    if (!splc_tcp_register(on_send, NULL)) {
        log_error(TAG, "splc_tcp_register failed");
    }
}