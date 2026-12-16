/* Host test of sx_tcp.c with a fake vendor socket API and a fake splc.
 * Run from SynaptixSDK/services/tcp/test (stubs are shared with the HTTP test):
 *   : > /tmp/splcopts.h
 *   L=../../../libs/simple_plc
 *   gcc -std=gnu11 -Wall -Wextra -DSPLC_TCP_ENABLE=1 -DSPLC_MQTT_ENABLE=1 '-DSX_TCP_TICK()=test_tick()' \
 *       -include w6x_api.h -I/tmp -I../../http/test/stub -I.. -I$L/config -I$L/services/plc_tcp_client \
 *       ../sx_tcp.c sx_tcp_host.c -o /tmp/sx_tcp_host && /tmp/sx_tcp_host */
#include <stdio.h>
#include <string.h>
#include "w6x_api.h"
#include "plc_tcp_client.h"
#include "sx_tcp.h"

static uint32_t g_now;
uint32_t test_tick(void) { return g_now; }
static int fails;
#define CHECK(n, c) do { if (c) printf("PASS  %s\n", n); else { printf("FAIL  %s\n", n); fails++; } } while (0)

/* fake splc */
static splc_tcp_send_fn g_fn;
static splc_tcp_config_t g_cfg[2];
static bool g_on[2], g_conn[2], g_wake[2];
static uint32_t g_gen;
static int g_done, g_ok, g_id;
bool splc_tcp_register(splc_tcp_send_fn fn, void *ctx) { (void)ctx; g_fn = fn; return true; }
bool splc_tcp_get(uint8_t s, splc_tcp_config_t *o) { if (!g_on[s]) return false; *o = g_cfg[s]; return true; }
uint32_t splc_tcp_generation(void) { return g_gen; }
void splc_tcp_set_connected(uint8_t s, bool c) { g_conn[s] = c; }
bool splc_tcp_take_wake(uint8_t s) { bool w = g_wake[s]; g_wake[s] = false; return w; }
void splc_tcp_complete(uint8_t s, uint16_t id, bool ok) { (void)s; g_done++; g_id = id; g_ok = ok; }

/* fake vendor */
static int conn_ok, dns_ok, chunk, send_fail, peer_gone, close_fail;
static uint32_t dns_takes;
static int n_dns, n_conn, n_send, n_close, n_sock, n_cmd;
static char sent[512]; static size_t sent_len;
int32_t W6X_Net_Inet_pton(int f, const char *s, void *d) { (void)f; (void)s; memset(d, 1, 4); return 1; }
W6X_Status_t W6X_Net_ResolveHostAddress(const char *l, uint8_t ip[4]) { (void)l; n_dns++; n_cmd++; g_now += dns_takes; memset(ip, 2, 4); return dns_ok ? W6X_STATUS_OK : W6X_STATUS_ERROR; }
static bool alloc_[8];
int32_t W6X_Net_Socket(int32_t f, int32_t t, int32_t p) { (void)f; (void)t; (void)p; alloc_[n_sock & 7] = true; return n_sock++ & 7; }
int32_t W6X_Net_Setsockopt(int32_t s, int32_t l, int32_t o, const void *v, socklen_t n) { (void)l; (void)v; (void)n; return (o == TCP_NODELAY && !alloc_[s]) ? -1 : 0; }
int32_t W6X_Net_Connect(int32_t s, const struct sockaddr *a, socklen_t l) { (void)a; (void)l; n_conn++; n_cmd++; if (!conn_ok) return -1; alloc_[s] = false; return 0; }
ssize_t W6X_Net_Send(int32_t s, const void *b, size_t n, int32_t f) { (void)s; (void)f; n_send++; n_cmd++; if (send_fail) return -1; if (chunk && n > (size_t)chunk) n = (size_t)chunk; memcpy(sent + sent_len, b, n); sent_len += n; return (ssize_t)n; }
ssize_t W6X_Net_Recv(int32_t s, void *b, size_t n, int32_t f) { (void)s; (void)b; (void)n; (void)f; n_cmd++; return peer_gone ? -1 : 0; }
int32_t W6X_Net_Close(int32_t s) { (void)s; n_close++; n_cmd++; return close_fail ? -1 : 0; }

static int max_cmd;
static void run(int passes, bool up) { for (int i = 0; i < passes; i++) { g_now += 10; int b = n_cmd; sx_tcp_service(g_now, up); if (n_cmd - b > max_cmd) max_cmd = n_cmd - b; } }

static void start(uint16_t delay, bool reg, uint16_t beat, const char *host)
{
    memset(g_cfg, 0, sizeof g_cfg); memset(alloc_, 0, sizeof alloc_);
    g_on[0] = true; g_on[1] = false; g_conn[0] = g_conn[1] = false; g_wake[0] = g_wake[1] = false;
    g_cfg[0].remote_port = 9000; g_cfg[0].reconnect_delay_sec = delay; g_cfg[0].registration = reg;
    g_cfg[0].heartbeat_interval_sec = beat;
    strcpy(g_cfg[0].remote_host, host); strcpy(g_cfg[0].registration_payload, "REG"); strcpy(g_cfg[0].heartbeat_payload, "HB");
    g_gen++; conn_ok = dns_ok = 1; chunk = send_fail = peer_gone = close_fail = 0; dns_takes = 0;
    n_dns = n_conn = n_send = n_close = n_sock = n_cmd = g_done = 0; sent_len = 0; memset(sent, 0, sizeof sent);
    sx_tcp_init();
}
static int push(uint16_t id) { splc_tcp_send_t r = { 0, id, "DATA", 4 }; return g_fn(&r, NULL); }

int main(void)
{
    start(5, false, 0, "10.0.0.1"); CHECK("registered", g_fn != NULL);
    CHECK("send refused before open", push(1) < 0);
    run(5, true); CHECK("delay 5: connects at once, IP skips DNS", g_conn[0] && n_conn == 1 && n_dns == 0);
    chunk = 3; CHECK("send accepted", push(7) == 0); CHECK("second refused while pending", push(8) < 0);
    run(3, true); CHECK("partial sends are continued, then complete ok", g_done == 1 && g_ok && g_id == 7 && !strcmp(sent, "DATA"));
    peer_gone = 1; run(200, true); CHECK("peer close: not connected, closed once", !g_conn[0] && n_close == 1);
    peer_gone = 0; run(300, true); CHECK("no reconnect before the delay", n_conn == 1);
    run(300, true); CHECK("reconnects after the delay", n_conn == 2 && g_conn[0]);
    send_fail = 1; push(9); run(2, true); CHECK("send failure: complete false, link closed", g_done == 2 && !g_ok && !g_conn[0]);

    start(5, true, 2, "srv.local"); run(10, true);
    CHECK("DNS, registration first, then open", n_dns == 1 && g_conn[0] && !strcmp(sent, "REG"));
    run(210, true); CHECK("heartbeat after its interval", !strcmp(sent, "REGHB"));
    run(2, false); CHECK("Wi-Fi down: closed", !g_conn[0] && n_close == 1);
    run(10, true); CHECK("Wi-Fi back: connects again without waiting", g_conn[0]);

    start(5, false, 0, "10.0.0.1"); conn_ok = 0; run(5, true); CHECK("connect failed: no close", n_conn == 1 && n_close == 0 && !g_conn[0]);
    run(600, true); CHECK("the same handle is used again", n_conn == 2 && n_sock == 1);

    start(0, false, 0, "10.0.0.1"); run(1000, true); CHECK("delay 0: no connect without a wake", n_conn == 0);
    conn_ok = 0; g_wake[0] = true; run(5, true); g_wake[0] = false; run(1000, true); CHECK("delay 0: one attempt per wake", n_conn == 1);
    conn_ok = 1; g_wake[0] = true; run(5, false); CHECK("wake kept while Wi-Fi is down", g_wake[0] && n_conn == 1);
    run(5, true); CHECK("... used when it is back", g_conn[0]);

    start(0, true, 0, "10.0.0.1"); g_wake[0] = true; run(10, true);
    g_cfg[0].remote_port = 9001; g_gen++; CHECK("stale config: send refused", push(3) < 0);
    run(10, true); CHECK("delay 0: port change closes and reconnects once", n_close == 1 && n_conn == 2 && g_conn[0]);
    g_gen++; run(10, true); CHECK("same config after COMMIT: link kept", n_close == 1 && n_conn == 2 && g_conn[0]);
    g_on[0] = false; g_gen++; run(10, true); CHECK("block disabled: closed", n_close == 2 && !g_conn[0]);

    start(5, false, 0, "srv.local"); dns_takes = 11000; run(5, true); CHECK("DNS 11 s: connect (15 s) not started", n_dns == 1 && n_conn == 0);
    start(5, false, 0, "srv.local"); dns_takes = 9900; run(5, true); CHECK("DNS 9.9 s: connect started", n_conn == 1 && g_conn[0]);

    start(5, false, 0, "10.0.0.1"); close_fail = 1; run(5, true); peer_gone = 1; run(150, true); peer_gone = 0; run(600, true);
    CHECK("failed close: a new handle", g_conn[0] && n_sock == 2);

    start(5, false, 0, "10.0.0.1"); g_on[1] = true; g_cfg[1] = g_cfg[0]; g_gen++; run(20, true);
    CHECK("both slots open", g_conn[0] && g_conn[1]);
    CHECK("never more than one blocking command per call", max_cmd == 1);
    printf("\n%s (%d FAIL)\n", fails ? "RESULT: FAIL" : "RESULT: ALL PASS", fails);
    return fails != 0;
}