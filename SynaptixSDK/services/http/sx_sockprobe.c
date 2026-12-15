/**
 * @file sx_sockprobe.c
 * @brief See sx_sockprobe.h. TEMPORARY socket probe (branch test/socket_probe), NOT part of the firmware.
 *
 * Phase 1 (SP_ROUNDS): once the Wi-Fi has an IP and MQTT is connected (SOCKPROBE_NEED_MQTT = 1) and this has
 * held for SOCKPROBE_SETTLE_MS, it asks the module for each link 0..4 (AT+CIPSTATE? through
 * W6X_Net_GetConnectionStatus) and logs the answers (a link with a port other than 0 is in use).
 * Phase 2 (SP_OPEN): it opens TCP connections to the PC (SOCKPROBE_TARGET_IP:PORT) one every
 * SOCKPROBE_OPEN_PERIOD_MS, keeps them open, and stops at the first failure. Log line "RESULT" gives how many
 * were open at that moment and whether socket() or connect() failed. Then it holds them for 5 s, asks the
 * links once more (verbose), closes them and stops.
 * Needs a listener on the PC that accepts and keeps every connection: tools/sockprobe_listener.py.
 *
 * How to read it: run it twice, MQTT connected (SOCKPROBE_NEED_MQTT 1) and MQTT off (NEED_MQTT 0, broker not
 * deployed). Same number of connections both times => MQTT does not use one of the module's links. One fewer
 * with MQTT on => it does. Run it with no Modbus TCP client connected and no HTTP slot enabled, because both
 * take a link / handle.
 * A socket whose connect() failed keeps its handle (W6X_Net_Close does nothing for it, see sx_http.c), so the
 * board must be reset before another run.
 */
#include "sx_sockprobe.h"

#if SPLC_SOCKPROBE

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "splc_log.h"
#include "w6x_api.h"

#define SOCKPROBE_NEED_MQTT   1       /* 1: wait for MQTT connected; 0: only wait for the Wi-Fi IP */
#define SOCKPROBE_SETTLE_MS   10000U  /* conditions must hold this long before the first query */
#define SOCKPROBE_PERIOD_MS   10000U  /* between two queries */
#define SOCKPROBE_ROUNDS      1U      /* baseline query rounds before the open phase */
#define SOCKPROBE_LINKS       5U      /* W61_NET_MAX_CONNECTIONS of the module driver */

#define SOCKPROBE_TARGET_IP   "192.168.110.180"   /* the PC that runs tools/sockprobe_listener.py */
#define SOCKPROBE_TARGET_PORT 9100U
#define SOCKPROBE_OPEN_MAX    8U      /* safety cap on the connections opened */
#define SOCKPROBE_OPEN_PERIOD_MS 2000U
#define SOCKPROBE_HOLD_MS     5000U

extern uint32_t HAL_GetTick(void);

static const char *SPROBE = "SPROBE";

static unsigned sockprobe_query(const char *label, bool verbose)
{
    unsigned used = 0U;

    for (uint8_t link = 0U; link < SOCKPROBE_LINKS; link++) {
        uint8_t  proto = 0U, type = 0U;
        uint32_t rip = 0U, rport = 0U, lport = 0U;
        const W6X_Status_t st = W6X_Net_GetConnectionStatus(link, &proto, &rip, &rport, &lport, &type);

        if (st != W6X_STATUS_OK) {
            log_warn(SPROBE, "%s link %u: query failed (%d)", label, (unsigned)link, (int)st);
            continue;
        }
        const bool in_use = (rport != 0U) || (lport != 0U);
        const uint8_t *b = (const uint8_t *)&rip;   /* byte order of the address is not verified: raw value is logged too */
        if (in_use) {
            used++;
        }
        if (verbose || in_use) {
            log_warn(SPROBE, "%s link %u: %s proto=%u type=%u (0 client, 1 server) remote=%u.%u.%u.%u:%u local_port=%u",
                     label, (unsigned)link, in_use ? "IN USE" : "free", (unsigned)proto, (unsigned)type,
                     (unsigned)b[0], (unsigned)b[1], (unsigned)b[2], (unsigned)b[3],
                     (unsigned)rport, (unsigned)lport);
        }
    }
    log_warn(SPROBE, "%s: %u of %u links in use", label, used, (unsigned)SOCKPROBE_LINKS);
    return used;
}

typedef enum { SP_WAIT = 0, SP_ROUNDS, SP_OPEN, SP_HOLD, SP_DONE } sockprobe_state_t;

static int32_t  s_sock[SOCKPROBE_OPEN_MAX];
static uint8_t  s_nopen;
static uint32_t s_ip;                                  /* target address, network order as the driver returns it */

/* Opens one more connection. Returns true to go on, false to stop (a failure, or the cap). */
static bool sockprobe_open_one(void)
{
    const unsigned n = (unsigned)s_nopen + 1U;
    char label[24];

    const int32_t s = W6X_Net_Socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s < 0) {
        log_warn(SPROBE, "RESULT: %u connection(s) open; open %u: W6X_Net_Socket FAILED (%d) = no free vendor handle",
                 (unsigned)s_nopen, n, (int)s);
        return false;
    }
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_len    = (uint8_t)sizeof(addr);
    addr.sin_family = AF_INET;
    addr.sin_port   = PP_HTONS(SOCKPROBE_TARGET_PORT);
    memcpy(&addr.sin_addr.s_addr, &s_ip, sizeof(s_ip));
    const int32_t r = W6X_Net_Connect(s, (const struct sockaddr *)&addr, (socklen_t)sizeof(addr));
    if (r != 0) {
        log_warn(SPROBE, "RESULT: %u connection(s) open; open %u: connect FAILED (%d), handle %d stays allocated%s",
                 (unsigned)s_nopen, n, (int)r, (int)s,
                 (n == 1U) ? " (the FIRST one failed: is the PC listener running and the address right?)" : "");
        return false;
    }
    s_sock[s_nopen++] = s;
    log_warn(SPROBE, "open %u: connect OK (handle %d)", n, (int)s);
    (void)snprintf(label, sizeof label, "after open %u", n);
    (void)sockprobe_query(label, false);
    if (s_nopen >= SOCKPROBE_OPEN_MAX) {
        log_warn(SPROBE, "RESULT: cap reached, %u connection(s) open, no failure", (unsigned)s_nopen);
        return false;
    }
    return true;
}

void sx_sockprobe_step(bool wifi_ip, bool mqtt_up)
{
    static sockprobe_state_t state = SP_WAIT;
    static uint32_t t0 = 0U, last_log = 0U;
    static uint8_t  round = 0U;
    const uint32_t  now = HAL_GetTick();

    if (state == SP_WAIT) {
#if SOCKPROBE_NEED_MQTT
        const bool ready = wifi_ip && mqtt_up;
#else
        const bool ready = wifi_ip;
#endif
        if (!ready) {
            t0 = now;                                  /* the settle time restarts */
            if ((uint32_t)(now - last_log) >= 5000U) {
                last_log = now;
                log_warn(SPROBE, "waiting: ip=%d mqtt=%d", (int)wifi_ip, (int)mqtt_up);
            }
        } else if ((uint32_t)(now - t0) >= SOCKPROBE_SETTLE_MS) {
            log_warn(SPROBE, "conditions met (ip=%d mqtt=%d), querying", (int)wifi_ip, (int)mqtt_up);
            t0 = now - SOCKPROBE_PERIOD_MS;            /* first query on the next pass */
            state = SP_ROUNDS;
        }
    }
    if (state == SP_ROUNDS && (uint32_t)(now - t0) >= SOCKPROBE_PERIOD_MS) {
        char label[24];
        t0 = now;
        round++;
        (void)snprintf(label, sizeof label, "round %u", (unsigned)round);
        (void)sockprobe_query(label, true);
        if (round >= SOCKPROBE_ROUNDS) {
            if (W6X_Net_Inet_pton(AF_INET, SOCKPROBE_TARGET_IP, &s_ip) != 1) {
                log_warn(SPROBE, "bad target address %s: open phase skipped, done", SOCKPROBE_TARGET_IP);
                state = SP_DONE;
            } else {
                log_warn(SPROBE, "open phase: up to %u connections to %s:%u, one every %u ms",
                         (unsigned)SOCKPROBE_OPEN_MAX, SOCKPROBE_TARGET_IP, (unsigned)SOCKPROBE_TARGET_PORT,
                         (unsigned)SOCKPROBE_OPEN_PERIOD_MS);
                t0 = now - SOCKPROBE_OPEN_PERIOD_MS;   /* first open on the next pass */
                state = SP_OPEN;
            }
        }
    }
    if (state == SP_OPEN && (uint32_t)(now - t0) >= SOCKPROBE_OPEN_PERIOD_MS) {
        t0 = now;
        if (!sockprobe_open_one()) {                   /* connect() blocks until the module answers */
            (void)sockprobe_query("final", true);
            t0 = HAL_GetTick();
            state = SP_HOLD;
        }
    }
    if (state == SP_HOLD && (uint32_t)(now - t0) >= SOCKPROBE_HOLD_MS) {
        for (uint8_t i = 0U; i < s_nopen; i++) {
            (void)W6X_Net_Close(s_sock[i]);
        }
        log_warn(SPROBE, "done: %u connection(s) closed. Reset the board before another run", (unsigned)s_nopen);
        s_nopen = 0U;
        state = SP_DONE;
    }
}

#endif /* SPLC_SOCKPROBE */