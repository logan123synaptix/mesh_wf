/**
 * @file st67_modbus_tcp_nos.c
 * @brief Modbus TCP slave over the ST67 vendor sockets, NON-OS build (no tasks).
 *
 * Same interface and same engine hand-over as st67_modbus_tcp.c (FreeRTOS build), but the two tasks
 * are replaced by ONE state machine, st67_modbus_tcp_service(), called from host_service() (not a
 * pump step: a pump step also runs nested inside other ST67 calls, and the vendor must not be
 * re-entered from there).
 *
 * Rule: a vendor call is made only when it is sure to return at once.
 *   - W6X_Net_Accept() loops forever while no link is connected and unused (pumped 100 ms waits), so it
 *     is called only when no client is held AND the data hook has reported data on some link.
 *   - W6X_Net_Recv() waits ~100 ms for the data semaphore when the socket is connected and has no
 *     data, so it is called only when the data hook has reported data (bit in s_data_mask).
 *   - The vendor tells the host nothing about CONNECTED / DISCONNECTED; the only event is
 *     W6X_NET_EVT_SOCK_DATA_ID, forwarded by the facade (st67w611_set_net_data_cb).
 *
 * Phase 1: ONE client (the module listens with backlog 1, so it has one connection link). A client that
 * went away without sending anything is noticed by a Recv/Send error, the idle timeout, or (optional,
 * ST67_MBTCP_NOS_POLL_MS) a connection status poll. Until then a new client waits.
 *
 * Request / answer: service() fills s_req and sets X_REQ_READY, then returns. engine_step() (pump) reads
 * it through tr_read() and answers through tr_write(); a later service() pass sends the answer if it is
 * younger than ST67_MBTCP_RESP_MS (older: dropped, like the FreeRTOS build).
 *
 * NOT verified on hardware: order CONNECTED -> SOCK_DATA, the link id of the client, Recv after the
 * peer closed, the cost of AT+CIPSTATE?.
 */
#include "st67_modbus_tcp.h"

#if !ST67_NON_OS
#error "st67_modbus_tcp_nos.c is the non-OS transport: build st67_modbus_tcp.c with FreeRTOS"
#endif

#if defined(ST67_ARCH) && (ST67_ARCH != 1)
#error "Modbus TCP slave needs the vendor socket API: ST67W611_ARCH T01 (AT, embedded LwIP)"
#endif

#include <string.h>

#include "st67w611.h"
#include "splc_log.h"
#include "w6x_api.h"

static const char *TAG = "MBTCP";

/* Millisecond tick used to time the vendor calls (the host test defines its own). */
#ifndef ST67_MBTCP_TICK
extern uint32_t HAL_GetTick(void);
#define ST67_MBTCP_TICK()  HAL_GetTick()
#endif

static uint32_t s_max_call_ms;                         /* slowest vendor call seen */

/* Bookkeeping of one timed vendor call. One shared function (not expanded at every call site: the 17 call
 * sites would cost about 1.3 KB of flash). A call slower than ST67_MBTCP_NOS_SLOW_MS is logged with its result
 * (a call that never returns cannot log: see the "calling accept" line before W6X_Net_Accept). */
static void __attribute__((noinline)) vcall_note(const char *name, uint32_t dt, int32_t r)
{
    if (dt > s_max_call_ms) {
        s_max_call_ms = dt;
    }
    if (dt >= ST67_MBTCP_NOS_SLOW_MS) {
        log_warn(TAG, "vendor call %s took %u ms -> %d", name, (unsigned)dt, (int)r);
    }
}
#define VCALL(NAME, EXPR)                                                                         \
    ({                                                                                            \
        const uint32_t t0_ = ST67_MBTCP_TICK();                                                   \
        __typeof__(EXPR) r_ = (EXPR);                                                             \
        vcall_note((NAME), (uint32_t)(ST67_MBTCP_TICK() - t0_), (int32_t)r_);                     \
        r_;                                                                                       \
    })

/* MBAP header: transaction(2) protocol(2) length(2), then `length` bytes (unit id + PDU). */
#define MBAP_HDR        6U
#define MBAP_MIN_LEN    2U
#define MBAP_MAX_LEN    254U
#define MBAP_MAX_ADU    (MBAP_HDR + MBAP_MAX_LEN)      /* 260 */
#define RX_BUF          (2U * MBAP_MAX_ADU)            /* one frame + the start of the next */

#define NOS_BACKLOG     1                              /* one client in phase 1 = one module link */
#define ACCEPT_RETRY_MS 500U
#define STALE_RETRY_MS  5000U
#define STAT_PERIOD_MS  10000U
#define ACCEPT_GIVEUP   6U                             /* failed Accepts before the data bit is dropped */

typedef enum { PH_LINK_DOWN = 0, PH_RELEASE_STALE, PH_OPEN, PH_LISTEN, PH_SERVE } phase_t;

/* Hand-over with the engine (one request at a time):
 * IDLE -> REQ_READY (service) -> REQ_TAKEN (engine read() got every byte)
 *      -> RSP_READY (engine write()) -> IDLE (service, after it sent the answer or gave up). */
enum { X_IDLE = 0, X_REQ_READY, X_REQ_TAKEN, X_RSP_READY };

static phase_t               s_phase = PH_LINK_DOWN;
static bool                (*s_link_up)(void);
static int32_t               s_listener = -1;
/* A listener whose Shutdown failed (Wi-Fi already down: AT+CIPSERVER=0 never reached the module). It must
 * be released before a new one is opened; W6X_Net_Close() cannot do it (acts on CONNECTED sockets only). */
static int32_t               s_stale_ls = -1;

static int32_t               s_client = -1;            /* vendor socket handle, -1 = none */
static uint8_t               s_link_id;                /* module link of the client (lowest bit at accept) */
static uint16_t              s_len;                    /* bytes in s_buf */
static uint32_t              s_last_rx_ms;
static uint32_t              s_partial_since_ms;
static uint8_t               s_buf[RX_BUF];

/* Bit n = the module reported data on link n and nobody has read it yet. Written by the hook (vendor
 * callback context), read and cleared by service(): only atomic operations touch it. */
static volatile uint32_t     s_data_mask;

static volatile uint8_t      s_x_state = X_IDLE;
static uint8_t               s_req[MBAP_MAX_ADU];
static volatile uint16_t     s_req_len;
static volatile uint16_t     s_req_pos;
static uint8_t               s_rsp[MBAP_MAX_ADU];
static volatile uint16_t     s_rsp_len;
static uint32_t              s_req_t0_ms;
static uint32_t              s_taken_ms;               /* engine read the whole request */
static uint32_t              s_rsp_at_ms;              /* engine wrote the answer */
static uint8_t               s_acc_fail;               /* consecutive failed Accepts */

static uint32_t              s_next_try_ms;            /* release / open / accept retry time */
static uint8_t               s_fail_streak;
static uint8_t               s_stale_tries;
static uint32_t              s_next_poll_ms;
static uint32_t              s_next_stat_ms;

static struct {
    uint32_t accepted, rejected, dropped, req, rsp, no_rsp, stale_data;
} s_stat;

/* ---- DIAG (temporary measurement; ST67_MBTCP_DIAG = 0 removes all of it) ---------------------------- */
#ifndef ST67_MBTCP_DIAG
#define ST67_MBTCP_DIAG 1
#endif
/* EXPERIMENT: busy-wait this many ms in the engine step on every ST67_MBTCP_TEST_STALL_EVERY-th request.
 * It emulates a blocking ECC computation in the super-loop (the pump, the IWDG supervisor and service()
 * all stop meanwhile). 0 = off. Try 300, then 800: the IWDG may reset the board, that is a result too. */
#ifndef ST67_MBTCP_TEST_STALL_MS
#define ST67_MBTCP_TEST_STALL_MS 0U
#endif
#ifndef ST67_MBTCP_TEST_STALL_EVERY
#define ST67_MBTCP_TEST_STALL_EVERY 20U
#endif

#if ST67_MBTCP_DIAG
#define DIAG_NB 6U
static const uint32_t k_lat_edge[DIAG_NB - 1U] = { 50U, 100U, 250U, 450U, 500U };
static const uint32_t k_gap_edge[DIAG_NB - 1U] = { 60U, 260U, 500U, 1000U, 2000U };
static uint32_t s_h_lat[DIAG_NB];                      /* request -> answer sent */
static uint32_t s_h_gap[DIAG_NB];                      /* time between two service() passes */
static uint32_t s_lat_max, s_take_max, s_eng_max, s_snd_max, s_gap_max;
static uint32_t s_last_svc_ms;
static bool     s_gap_valid;
static uint32_t s_next_diag_ms;

static uint32_t diag_bucket(const uint32_t *edge, uint32_t v)
{
    uint32_t i = 0U;
    while (i < (DIAG_NB - 1U) && v >= edge[i]) {
        i++;
    }
    return i;
}

static void diag_gap(uint32_t now)
{
    if (s_gap_valid) {
        const uint32_t g = (uint32_t)(now - s_last_svc_ms);
        s_h_gap[diag_bucket(k_gap_edge, g)]++;
        if (g > s_gap_max) {
            s_gap_max = g;
        }
    }
    s_last_svc_ms = now;
    s_gap_valid = true;
}

/* take = request read by service() -> engine read it; eng = engine read -> engine answered;
 * snd = answer ready -> answer sent (this is the wait for the next service() pass plus the Send call). */
static void diag_lat(uint32_t t_req, uint32_t t_taken, uint32_t t_rsp)
{
    const uint32_t t_end = ST67_MBTCP_TICK();
    const uint32_t tot = (uint32_t)(t_end - t_req);
    const uint32_t take = (uint32_t)(t_taken - t_req);
    const uint32_t eng = (uint32_t)(t_rsp - t_taken);
    const uint32_t snd = (uint32_t)(t_end - t_rsp);
    s_h_lat[diag_bucket(k_lat_edge, tot)]++;
    if (tot > s_lat_max)   { s_lat_max = tot; }
    if (take > s_take_max) { s_take_max = take; }
    if (eng > s_eng_max)   { s_eng_max = eng; }
    if (snd > s_snd_max)   { s_snd_max = snd; }
}

static void diag_report(uint32_t now)
{
    if ((int32_t)(now - s_next_diag_ms) < 0) {      /* not due yet (due() is defined further down) */
        return;
    }
    s_next_diag_ms = now + STAT_PERIOD_MS;
    log_info(TAG, "DIAG lat ms <50:%u <100:%u <250:%u <450:%u <500:%u >=500:%u",
             (unsigned)s_h_lat[0], (unsigned)s_h_lat[1], (unsigned)s_h_lat[2], (unsigned)s_h_lat[3],
             (unsigned)s_h_lat[4], (unsigned)s_h_lat[5]);
    log_info(TAG, "DIAG lat max tot=%u take=%u eng=%u snd=%u | req=%u rsp=%u no_rsp=%u dropped=%u",
             (unsigned)s_lat_max, (unsigned)s_take_max, (unsigned)s_eng_max, (unsigned)s_snd_max,
             (unsigned)s_stat.req, (unsigned)s_stat.rsp, (unsigned)s_stat.no_rsp, (unsigned)s_stat.dropped);
    log_info(TAG, "DIAG gap ms <60:%u <260:%u <500:%u <1000:%u <2000:%u >=2000:%u max=%u max_call=%u",
             (unsigned)s_h_gap[0], (unsigned)s_h_gap[1], (unsigned)s_h_gap[2], (unsigned)s_h_gap[3],
             (unsigned)s_h_gap[4], (unsigned)s_h_gap[5], (unsigned)s_gap_max, (unsigned)s_max_call_ms);
    log_info(TAG, "DIAG state phase=%u client=%d link=%u accepted=%u rejected=%u stale_data=%u idle=%u ms",
             (unsigned)s_phase, (int)s_client, (unsigned)s_link_id, (unsigned)s_stat.accepted,
             (unsigned)s_stat.rejected, (unsigned)s_stat.stale_data,
             (unsigned)((s_client >= 0) ? (uint32_t)(now - s_last_rx_ms) : 0U));
}
#define DIAG_GAP(NOW)          diag_gap(NOW)
#define DIAG_GAP_RESET()       (s_gap_valid = false)
#define DIAG_LAT(A, B, C)      diag_lat((A), (B), (C))
#define DIAG_REPORT(NOW)       diag_report(NOW)
#else
#define DIAG_GAP(NOW)          ((void)0)
#define DIAG_GAP_RESET()       ((void)0)
#define DIAG_LAT(A, B, C)      ((void)0)
#define DIAG_REPORT(NOW)       ((void)0)
#endif

#if ST67_MBTCP_TEST_STALL_MS > 0U
static void test_stall(void)
{
    static uint32_t n;
    if ((++n % ST67_MBTCP_TEST_STALL_EVERY) != 0U) {
        return;
    }
    log_warn(TAG, "TEST: stalling the engine step for %u ms (request %u)", (unsigned)ST67_MBTCP_TEST_STALL_MS,
             (unsigned)n);
    const uint32_t t0 = ST67_MBTCP_TICK();
    while ((uint32_t)(ST67_MBTCP_TICK() - t0) < (uint32_t)ST67_MBTCP_TEST_STALL_MS) {
    }
}
#endif
/* ---- end DIAG --------------------------------------------------------------------------------------- */

static bool due(uint32_t now, uint32_t t)
{
    return (int32_t)(now - t) >= 0;
}

static void x_set(uint8_t st)
{
    __atomic_store_n(&s_x_state, st, __ATOMIC_SEQ_CST);
}

static uint8_t x_get(void)
{
    return __atomic_load_n(&s_x_state, __ATOMIC_SEQ_CST);
}

/* ---------------------------------------------------------------------------------------- */
/* Hook: vendor callback context, must not block and must not call the vendor                 */
/* ---------------------------------------------------------------------------------------- */

static void on_net_data(uint32_t link_id, uint32_t length, void *ctx)
{
    (void)length;
    (void)ctx;
    if (link_id < 32U) {
        (void)__atomic_fetch_or(&s_data_mask, 1UL << link_id, __ATOMIC_SEQ_CST);
    }
}

static uint32_t mask_take_all(void)
{
    return __atomic_exchange_n(&s_data_mask, 0U, __ATOMIC_SEQ_CST);
}

static void mask_rearm(uint32_t bits)
{
    (void)__atomic_fetch_or(&s_data_mask, bits, __ATOMIC_SEQ_CST);
}

/* ---------------------------------------------------------------------------------------- */
/* Engine side: called from the engine step, never blocks                                     */
/* ---------------------------------------------------------------------------------------- */

static int32_t tr_read(uint8_t *buf, uint16_t count, int32_t timeout_ms, void *ctx)
{
    (void)timeout_ms;
    (void)ctx;
    if (x_get() != X_REQ_READY) {
        return 0;                              /* no request (or no client): not an error */
    }
#if ST67_MBTCP_TEST_STALL_MS > 0U
    if (s_req_pos == 0U) {
        test_stall();
    }
#endif
    const uint16_t left = (uint16_t)(s_req_len - s_req_pos);
    const uint16_t n = (count < left) ? count : left;
    memcpy(buf, &s_req[s_req_pos], n);
    s_req_pos = (uint16_t)(s_req_pos + n);
    if (s_req_pos >= s_req_len) {
        s_taken_ms = ST67_MBTCP_TICK();
        x_set(X_REQ_TAKEN);                    /* the whole frame is with the library now */
    }
    return (int32_t)n;
}

static int32_t tr_write(const uint8_t *buf, uint16_t count, int32_t timeout_ms, void *ctx)
{
    (void)timeout_ms;
    (void)ctx;
    if (x_get() != X_REQ_TAKEN || count == 0U || count > MBAP_MAX_ADU) {
        return -1;                             /* nobody waits for it (answer came too late) */
    }
    memcpy(s_rsp, buf, count);
    s_rsp_len = count;
    s_rsp_at_ms = ST67_MBTCP_TICK();
    x_set(X_RSP_READY);
    return (int32_t)count;
}

/* ---------------------------------------------------------------------------------------- */
/* Frames                                                                                     */
/* ---------------------------------------------------------------------------------------- */

/* 1 = complete frame (*adu = its length), 0 = need more bytes, -1 = not Modbus TCP. */
static int frame_check(const uint8_t *b, uint16_t len, uint16_t *adu)
{
    if (len >= 4U && (b[2] != 0U || b[3] != 0U)) {
        return -1;                             /* protocol id must be 0 */
    }
    if (len < MBAP_HDR) {
        return 0;
    }
    const uint16_t l = (uint16_t)(((uint16_t)b[4] << 8) | b[5]);
    if (l < MBAP_MIN_LEN || l > MBAP_MAX_LEN) {
        return -1;
    }
    if (len < (uint16_t)(MBAP_HDR + l)) {
        return 0;
    }
    *adu = (uint16_t)(MBAP_HDR + l);
    return 1;
}

static void client_drop(const char *why)
{
    log_info(TAG, "client socket %d closed: %s", (int)s_client, why);   /* DIAG: was log_debug (hidden at level 3) */
    (void)VCALL("close", W6X_Net_Close(s_client));
    s_client = -1;
    s_len = 0U;
    /* Only this client's link: data of a NEW connection on another link must still wake the Accept. */
    (void)__atomic_fetch_and(&s_data_mask, ~(1UL << s_link_id), __ATOMIC_SEQ_CST);
    x_set(X_IDLE);
    s_stat.dropped++;
    s_phase = PH_LISTEN;
}

/* ---------------------------------------------------------------------------------------- */
/* Listener                                                                                   */
/* ---------------------------------------------------------------------------------------- */

/* Stops the server and frees the driver socket. true = released. A failed release is kept in s_stale_ls. */
static bool release_listener(int32_t ls)
{
    const int32_t r = VCALL("shutdown", W6X_Net_Shutdown(ls, 1));
    if (r == 0) {
        return true;
    }
    log_warn(TAG, "listener %d shutdown failed (%d)", (int)ls, (int)r);
    s_stale_ls = ls;
    return false;
}

static bool release_stale_listener(void)
{
    const int32_t ls = s_stale_ls;
    if (ls < 0) {
        return true;
    }
    if (VCALL("shutdown(stale)", W6X_Net_Shutdown(ls, 1)) != 0) {
        return false;
    }
    s_stale_ls = -1;
    log_debug(TAG, "stale listener %d released", (int)ls);
    return true;
}

static int32_t open_listener(void)
{
    const int32_t s = W6X_Net_Socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s < 0) {
        log_warn(TAG, "W6X_Net_Socket failed (%d)", (int)s);
        return -1;
    }

    /* Accepted sockets inherit this. 0 = one ~100 ms wait per W6X_Net_Recv; the vendor default (10 s) would
     * stall host_service() for seconds, so a failure here is a failure to open. */
    const int32_t zero = 0;
    if (VCALL("setsockopt", W6X_Net_Setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &zero, (socklen_t)sizeof(zero))) != 0) {
        log_warn(TAG, "W6X_Net_Setsockopt(SO_RCVTIMEO) failed");
        (void)release_listener(s);
        return -1;
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_len         = (uint8_t)sizeof(addr);
    addr.sin_family      = AF_INET;
    addr.sin_port        = PP_HTONS(ST67_MBTCP_PORT);
    addr.sin_addr.s_addr = 0U;

    if (VCALL("bind", W6X_Net_Bind(s, (const struct sockaddr *)&addr, (socklen_t)sizeof(addr))) != 0) {
        log_warn(TAG, "W6X_Net_Bind failed");
        (void)release_listener(s);
        return -1;
    }
    /* sends AT+CIPSERVERMAXCONN=<n> and AT+CIPSERVER=1,<port>,"TCP" */
    if (VCALL("listen", W6X_Net_Listen(s, NOS_BACKLOG)) != 0) {
        log_warn(TAG, "W6X_Net_Listen failed (firmware or no free connection)");
        (void)release_listener(s);
        return -1;
    }
    return s;
}

/* Wi-Fi lost: close the client, then the listener. Best effort: the AT commands may fail while the link
 * is down. NOT verified on hardware. */
static void teardown(void)
{
    if (s_client >= 0) {
        (void)VCALL("close", W6X_Net_Close(s_client));
        s_client = -1;
    }
    s_len = 0U;
    (void)mask_take_all();
    x_set(X_IDLE);

    const int32_t ls = s_listener;
    if (ls >= 0) {
        const int32_t r = VCALL("shutdown", W6X_Net_Shutdown(ls, 1));
        log_debug(TAG, "listener %d shutdown -> %d", (int)ls, (int)r);
        s_listener = -1;
        if (r != 0) {
            s_stale_ls = ls;                   /* released later, before the next listen */
            log_warn(TAG, "listener %d not released (%d): it is retried when the link is back",
                     (int)ls, (int)r);
        }
    }
}

/* ---------------------------------------------------------------------------------------- */
/* Phases                                                                                     */
/* ---------------------------------------------------------------------------------------- */

static void phase_release_stale(uint32_t now)
{
    if (!due(now, s_next_try_ms)) {
        return;
    }
    if (release_stale_listener()) {
        s_stale_tries = 0U;
        s_phase = PH_OPEN;
        s_next_try_ms = now;
        return;
    }
    if (++s_stale_tries >= 12U) {              /* ~1 min of 5 s tries */
        s_stale_tries = 0U;
        log_warn(TAG, "listener still not released: the ST67 may need a reset");
    }
    s_next_try_ms = now + STALE_RETRY_MS;
}

static void phase_open(uint32_t now)
{
    if (!due(now, s_next_try_ms)) {
        return;
    }
    const int32_t ls = open_listener();
    if (ls < 0) {
        if (s_fail_streak < 0xFFU) {
            s_fail_streak++;
        }
        /* 5 s, then 10, 20, 40, 60 s: each try sends AT commands to the module. */
        uint32_t wait = (s_fail_streak >= 5U) ? 60000U : (5000UL << (s_fail_streak - 1U));
        if (wait > 60000U) {
            wait = 60000U;
        }
        s_next_try_ms = now + wait;
        if (s_stale_ls >= 0) {
            s_phase = PH_RELEASE_STALE;        /* never open on top of a leaked socket */
        }
        return;
    }
    s_fail_streak = 0U;
    s_listener = ls;
    (void)mask_take_all();                     /* nothing can belong to a client of this listener yet */
    s_phase = PH_LISTEN;
    log_debug(TAG, "Modbus TCP slave listening on port %u (1 client)", (unsigned)ST67_MBTCP_PORT);
}

/* No client held: accept only when the hook reported data (so the connection exists and Accept returns
 * at once). The link is checked first with a status query: a link that already closed would leave
 * Accept waiting for ever. */
static void phase_listen(uint32_t now)
{
    if (!due(now, s_next_try_ms)) {
        return;
    }
    const uint32_t bits = __atomic_load_n(&s_data_mask, __ATOMIC_SEQ_CST);
    if (bits == 0U) {
        return;                                /* Accept is NEVER called without data */
    }
    uint8_t link = 0U;
    while (((bits >> link) & 1U) == 0U) {
        link++;
    }

    uint8_t  proto = 0U, type = 0U;
    uint32_t rip = 0U, rport = 0U, lport = 0U;
    const W6X_Status_t gs = VCALL("connstatus", W6X_Net_GetConnectionStatus(link, &proto, &rip, &rport, &lport, &type));
    if (gs != W6X_STATUS_OK || rport == 0U) {
        /* gone (or the query failed): forget that data, never call Accept for it */
        (void)__atomic_fetch_and(&s_data_mask, ~(1UL << link), __ATOMIC_SEQ_CST);
        s_stat.stale_data++;
        log_info(TAG, "data on link %u but no such connection (status %d): ignored", (unsigned)link,
                  (int)gs);
        return;
    }

    struct sockaddr_in peer;
    memset(&peer, 0, sizeof(peer));
    socklen_t plen = (socklen_t)sizeof(peer);
    /* The only call that can wait for ever: this line is the last one in the log if it does. */
    log_info(TAG, "calling accept: data on link %u, listener %d", (unsigned)link, (int)s_listener);
    const int32_t c = VCALL("accept", W6X_Net_Accept(s_listener, (struct sockaddr *)&peer, &plen));
    if (c < 0) {
        if (s_acc_fail < 0xFFU) {
            s_acc_fail++;
        }
        if (s_acc_fail >= ACCEPT_GIVEUP) {
            /* Not looping for ever on a connection the vendor does not hand out. */
            (void)__atomic_fetch_and(&s_data_mask, ~(1UL << link), __ATOMIC_SEQ_CST);
            s_stat.stale_data++;
            log_warn(TAG, "accept failed %u times (%d): data on link %u dropped", (unsigned)s_acc_fail,
                     (int)c, (unsigned)link);
            s_acc_fail = 0U;
            s_next_try_ms = now + ACCEPT_RETRY_MS;
            return;
        }
        if (s_acc_fail == 1U) {
            log_warn(TAG, "accept failed (%d): retrying with a growing delay", (int)c);
        }
        s_next_try_ms = now + (ACCEPT_RETRY_MS << ((s_acc_fail > 4U) ? 3U : (s_acc_fail - 1U)));
        return;
    }
    s_acc_fail = 0U;

    const uint8_t *ip = (const uint8_t *)&peer.sin_addr.s_addr;
    s_stat.accepted++;
    log_info(TAG, "client connected: socket %d link %u from %u.%u.%u.%u:%u", (int)c, (unsigned)link,
             (unsigned)ip[0], (unsigned)ip[1], (unsigned)ip[2], (unsigned)ip[3],
             (unsigned)PP_HTONS(peer.sin_port));
    s_client           = c;
    s_link_id          = link;
    s_len              = 0U;
    s_last_rx_ms       = now;
    s_partial_since_ms = now;
    s_next_poll_ms     = now + ST67_MBTCP_NOS_POLL_MS;
    x_set(X_IDLE);
    s_phase = PH_SERVE;                        /* the data bit stays set: the first Recv follows at once */
}

/* One Recv, only when the hook reported data. */
static bool recv_step(uint32_t now)
{
    const uint16_t space = (uint16_t)(RX_BUF - s_len);
    if (space == 0U) {
        client_drop("receive buffer full");
        return false;
    }
    /* Take only this client's bit: the bit of another link belongs to a new connection. */
    const uint32_t bits = __atomic_fetch_and(&s_data_mask, ~(1UL << s_link_id), __ATOMIC_SEQ_CST) &
                          (1UL << s_link_id);
    if (bits == 0U) {
        return true;
    }
    const ssize_t n = VCALL("recv", W6X_Net_Recv(s_client, &s_buf[s_len], space, 0));
    if (n > 0) {
        if (s_len == 0U) {
            s_partial_since_ms = now;
        }
        s_len = (uint16_t)(s_len + (uint16_t)n);
        s_last_rx_ms = now;
        if ((uint16_t)n == space) {
            mask_rearm(bits);                  /* the buffer was the limit: more may be waiting */
        }
    } else if (n == -2) {
        mask_rearm(bits);                      /* BUSY: the data is still there */
    } else if (n < 0) {
        client_drop("disconnected or receive error");
        return false;
    }
    return true;
}

static void dispatch_frame(uint32_t now)
{
    uint16_t adu = 0U;
    const int st = frame_check(s_buf, s_len, &adu);
    if (st < 0) {
        client_drop("not a Modbus TCP frame");
        return;
    }
    if (st == 0) {
        return;
    }
    memcpy(s_req, s_buf, adu);
    s_req_len = adu;
    s_req_pos = 0U;
    memmove(s_buf, &s_buf[adu], (size_t)(s_len - adu));
    s_len = (uint16_t)(s_len - adu);
    s_partial_since_ms = now;
    s_req_t0_ms = now;
    s_stat.req++;
    x_set(X_REQ_READY);
}

static void request_gave_up(const char *what, uint32_t now)
{
    const uint8_t xs = x_get();
    const uint8_t fc = (s_req_len > 7U) ? s_req[7] : 0U;
    /* Where the time went: waiting for the engine to read it, the engine itself, or waiting for service(). */
    if (xs == X_RSP_READY) {
        log_warn(TAG, "%s in %u ms (fc=0x%02X): engine read it after %u ms, answered %u ms later, "
                      "service() got to it at %u ms: request dropped",
                 what, (unsigned)ST67_MBTCP_RESP_MS, (unsigned)fc, (unsigned)(s_taken_ms - s_req_t0_ms),
                 (unsigned)(s_rsp_at_ms - s_taken_ms), (unsigned)(now - s_req_t0_ms));
    } else {
        log_warn(TAG, "%s in %u ms (fc=0x%02X, state %u): request dropped", what,
                 (unsigned)ST67_MBTCP_RESP_MS, (unsigned)fc, (unsigned)xs);
    }
    x_set(X_IDLE);
    s_stat.no_rsp++;
}

static void phase_serve(uint32_t now)
{
    const uint8_t xs = x_get();
    const bool late = ((uint32_t)(now - s_req_t0_ms) > ST67_MBTCP_RESP_MS);

    if (xs == X_REQ_READY || xs == X_REQ_TAKEN) {
        if (late) {
            request_gave_up("no answer from the engine", now);   /* the master times out; keep the client */
        }
        return;                                /* the engine step works on it */
    }
    if (xs == X_RSP_READY) {
        if (late) {
            request_gave_up("answer too late", now);
            return;
        }
        const uint16_t rlen = s_rsp_len;
        const ssize_t sent = VCALL("send", W6X_Net_Send(s_client, s_rsp, rlen, 0));
        x_set(X_IDLE);
        if (sent != (ssize_t)rlen) {
            log_warn(TAG, "send failed (%d of %u bytes)", (int)sent, (unsigned)rlen);
            client_drop("send error");
            return;
        }
        s_stat.rsp++;
        DIAG_LAT(s_req_t0_ms, s_taken_ms, s_rsp_at_ms);
        log_debug(TAG, "req %uB -> rsp %uB in %u ms (tid=0x%02X%02X fc=0x%02X)", (unsigned)s_req_len,
                  (unsigned)rlen, (unsigned)(now - s_req_t0_ms), (unsigned)s_req[0], (unsigned)s_req[1],
                  (unsigned)((s_req_len > 7U) ? s_req[7] : 0U));
        return;
    }

    /* X_IDLE: a buffered frame first, else one Recv (only on data), then at most one frame to the engine. */
    uint16_t adu = 0U;
    if (frame_check(s_buf, s_len, &adu) != 1) {
        if (!recv_step(now)) {
            return;
        }
    }
    dispatch_frame(now);
    if (s_client < 0 || x_get() != X_IDLE) {
        return;
    }

    if (s_len > 0U && (uint32_t)(now - s_partial_since_ms) > ST67_MBTCP_PARTIAL_MS) {
        client_drop("incomplete frame timeout");
        return;
    }
    if (ST67_MBTCP_NOS_IDLE_MS != 0U && (uint32_t)(now - s_last_rx_ms) > ST67_MBTCP_NOS_IDLE_MS) {
        client_drop("idle timeout");
        return;
    }
#if ST67_MBTCP_NOS_POLL_MS != 0U
    if (due(now, s_next_poll_ms)) {
        uint8_t  proto = 0U, type = 0U;
        uint32_t rip = 0U, rport = 0U, lport = 0U;
        s_next_poll_ms = now + ST67_MBTCP_NOS_POLL_MS;
        if (VCALL("connstatus", W6X_Net_GetConnectionStatus(s_link_id, &proto, &rip, &rport, &lport, &type)) ==
            W6X_STATUS_OK &&
            rport == 0U) {
            client_drop("link closed (status poll)");
        }
    }
#endif
}

/* ---------------------------------------------------------------------------------------- */

void st67_modbus_tcp_service(uint32_t now_ms)
{
    if (s_link_up == NULL) {
        return;
    }
    if (!s_link_up()) {
        DIAG_GAP_RESET();
        if (s_phase != PH_LINK_DOWN) {
            log_warn(TAG, "Wi-Fi link down: closing the client and the listener");
            teardown();
            s_phase = PH_LINK_DOWN;
        }
        return;
    }
    if (s_phase == PH_LINK_DOWN) {
        s_phase = PH_RELEASE_STALE;
        s_next_try_ms = now_ms;
        s_stale_tries = 0U;
    }

    DIAG_GAP(now_ms);
    switch (s_phase) {
    case PH_RELEASE_STALE: phase_release_stale(now_ms); break;
    case PH_OPEN:          phase_open(now_ms);          break;
    case PH_LISTEN:        phase_listen(now_ms);        break;
    default:               break;
    }
    if (s_phase == PH_SERVE) {                 /* also right after the accept above */
        phase_serve(now_ms);
    }

    DIAG_REPORT(now_ms);
    if (due(now_ms, s_next_stat_ms)) {
        s_next_stat_ms = now_ms + STAT_PERIOD_MS;
        log_debug(TAG, "stats client=%d accepted=%u rejected=%u dropped=%u req=%u rsp=%u no_rsp=%u "
                       "stale_data=%u max_call=%ums",
                  (int)(s_client >= 0), (unsigned)s_stat.accepted, (unsigned)s_stat.rejected,
                  (unsigned)s_stat.dropped, (unsigned)s_stat.req, (unsigned)s_stat.rsp,
                  (unsigned)s_stat.no_rsp, (unsigned)s_stat.stale_data, (unsigned)s_max_call_ms);
    }
}

bool st67_modbus_tcp_create(modbus_transport_t *out, bool (*link_up)(void))
{
    static bool created;
    if (out == NULL || link_up == NULL || created) {
        return false;
    }

    s_link_up   = link_up;
    s_listener  = -1;
    s_stale_ls  = -1;
    s_client    = -1;
    s_len       = 0U;
    s_data_mask = 0U;
    s_phase     = PH_LINK_DOWN;
    x_set(X_IDLE);

    st67w611_set_net_data_cb(on_net_data, NULL);

    memset(out, 0, sizeof(*out));
    out->ctx     = NULL;
    out->read    = tr_read;
    out->write   = tr_write;
    out->process = NULL;
    out->kind    = MODBUS_TRANSPORT_KIND_TCP;
    out->unit_id = 1U;          /* ignored for TCP */

    created = true;
    log_debug(TAG, "created (non-OS): port %u, 1 client, waiting for a Wi-Fi IP", (unsigned)ST67_MBTCP_PORT);
    return true;
}