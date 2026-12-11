/* Host test of sx_http.c with a fake vendor socket API and a fake splc. */
#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include "w6x_api.h"
#include "plc_http.h"
#include "sx_http.h"

static uint32_t g_now;
uint32_t test_tick(void) { return g_now; }

static int fails;
#define CHECK(c, name) do { if (c) printf("PASS  %s\n", name); else { printf("FAIL  %s\n", name); fails++; } } while (0)

/* fake splc */
static splc_http_request_fn g_fn;
bool splc_http_register(splc_http_request_fn fn, void *ctx) { (void)ctx; g_fn = fn; return true; }
static int g_done, g_slot, g_id, g_st, g_err;
void splc_http_complete(uint8_t slot, uint16_t id, uint16_t st, bool err)
{ g_done++; g_slot = slot; g_id = id; g_st = st; g_err = err; }

/* fake vendor */
static int dns_ok = 1, conn_ok = 1, sock_ok = 1, send_ret = -99, close_calls, sock_calls, nodelay_ok;
static char sent[2048]; static size_t sent_len;
static const char *reply; static size_t reply_pos; static int reply_closed;
static uint8_t last_ip[4]; static uint16_t last_port;
int32_t W6X_Net_Inet_pton(int f, const char *s, void *d)
{ (void)f; unsigned a,b,c,e; if (sscanf(s, "%u.%u.%u.%u", &a,&b,&c,&e) != 4) return 0;
  uint8_t *p = d; p[0]=a; p[1]=b; p[2]=c; p[3]=e; return 1; }
W6X_Status_t W6X_Net_ResolveHostAddress(const char *l, uint8_t ip[4])
{ (void)l; if (!dns_ok) return W6X_STATUS_ERROR; ip[0]=10; ip[1]=0; ip[2]=0; ip[3]=7; return W6X_STATUS_OK; }
int32_t W6X_Net_Socket(int32_t f, int32_t t, int32_t p) { (void)f;(void)t;(void)p; sock_calls++; return sock_ok ? 3 : -1; }
int32_t W6X_Net_Setsockopt(int32_t s, int32_t lvl, int32_t o, const void *v, socklen_t l)
{ (void)s;(void)lvl;(void)v;(void)l; return (o == TCP_NODELAY) ? (nodelay_ok ? 0 : -1) : 0; }
int32_t W6X_Net_Connect(int32_t s, const struct sockaddr *a, socklen_t l)
{ (void)s;(void)l; const struct sockaddr_in *x = (const void *)a; memcpy(last_ip, &x->sin_addr.s_addr, 4);
  last_port = PP_HTONS(x->sin_port); return conn_ok ? 0 : -1; }
ssize_t W6X_Net_Send(int32_t s, const void *b, size_t n, int32_t f)
{ (void)s;(void)f; if (send_ret != -99) return send_ret; memcpy(sent + sent_len, b, n); sent_len += n; return (ssize_t)n; }
ssize_t W6X_Net_Recv(int32_t s, void *b, size_t n, int32_t f)
{ (void)s;(void)f; if (reply_closed) return -1; if (!reply || reply_pos >= strlen(reply)) return 0;
  size_t k = strlen(reply) - reply_pos; if (k > n) k = n; memcpy(b, reply + reply_pos, k); reply_pos += k; return (ssize_t)k; }
int32_t W6X_Net_Close(int32_t s) { (void)s; close_calls++; return 0; }

static splc_http_request_t mk(const char *url, uint16_t id, uint16_t to)
{ splc_http_request_t r; memset(&r, 0, sizeof r); r.slot = 2; r.req_id = id; r.method = 1; r.timeout_sec = to;
  r.url = url; r.headers = "Content-Type: application/json\r\n"; r.body = "{\"a\":1}"; r.body_len = 7; return r; }
static void reset(void)
{ dns_ok = conn_ok = sock_ok = 1; send_ret = -99; nodelay_ok = 0; sent_len = 0; memset(sent, 0, sizeof sent);
  reply = NULL; reply_pos = 0; reply_closed = 0; g_done = 0; close_calls = 0; sock_calls = 0; }
static void run(int passes) { for (int i = 0; i < passes; i++) { g_now += 10; sx_http_service(g_now, true); } }

int main(void)
{
    sx_http_init();
    CHECK(g_fn != NULL, "registered");

    reset(); splc_http_request_t r = mk("http://10.0.0.5:8080/in?x=1", 1, 5);
    CHECK(g_fn(&r, NULL) == 0, "accepted");
    CHECK(g_fn(&r, NULL) < 0, "second request refused while busy");
    reply = "HTTP/1.1 201 Created\r\nX: y\r\n\r\n";
    run(10);
    CHECK(g_done == 1 && g_st == 201 && !g_err && g_id == 1 && g_slot == 2, "status 201");
    CHECK(strstr(sent, "POST /in?x=1 HTTP/1.1\r\nHost: 10.0.0.5:8080\r\n") == sent, "request line + Host");
    CHECK(strstr(sent, "Content-Length: 7\r\n") && strstr(sent, "\r\n\r\n{\"a\":1}"), "length + body");
    CHECK(last_port == 8080 && last_ip[3] == 5, "ip/port");
    CHECK(close_calls == 1, "socket closed once");

    reset(); r = mk("http://example.com", 2, 5); r.method = 2; g_fn(&r, NULL);
    reply = "HTTP/1.0 404 Not Found\r\n"; run(10);
    CHECK(g_st == 404 && !g_err, "404 is a status, not a transport error");
    CHECK(strncmp(sent, "PUT / HTTP/1.1", 14) == 0 && last_port == 80 && last_ip[3] == 7, "PUT, default path/port, DNS");

    reset(); dns_ok = 0; r = mk("http://nohost.invalid/", 3, 5); g_fn(&r, NULL); run(3);
    CHECK(g_done == 1 && g_err && g_st == 0 && g_id == 3, "DNS failure");
    CHECK(close_calls == 0, "no close when never connected");

    reset(); conn_ok = 0; r = mk("http://10.0.0.5/", 4, 5); g_fn(&r, NULL); run(5);
    CHECK(g_done == 1 && g_err, "connect failure");
    reset(); nodelay_ok = 1; r = mk("http://10.0.0.5/", 5, 5); g_fn(&r, NULL); reply = "HTTP/1.1 200 OK\r\n\r\n"; run(10);
    CHECK(g_st == 200 && sock_calls == 0, "handle kept after failed connect is reused");

    reset(); r = mk("http://10.0.0.5/", 6, 5); g_fn(&r, NULL); reply_closed = 1; run(10);
    CHECK(g_done == 1 && g_err, "peer closes without status");
    reset(); r = mk("http://10.0.0.5/", 7, 5); g_fn(&r, NULL); reply = "garbage garbage garbage\r\n"; run(10);
    CHECK(g_done == 1 && g_err, "not an HTTP answer");

    reset(); r = mk("http://10.0.0.5/", 8, 2); g_fn(&r, NULL); run(5);
    CHECK(g_done == 0, "waiting for answer, not done yet");
    run(250);
    CHECK(g_done == 1 && g_err && g_st == 0, "timeout");

    reset(); r = mk("http://10.0.0.5/", 9, 5); g_fn(&r, NULL); run(3);
    g_now += 10; sx_http_service(g_now, false);
    CHECK(g_done == 1 && g_err, "Wi-Fi down ends the request");

    reset(); r = mk("https://10.0.0.5/", 10, 5); CHECK(g_fn(&r, NULL) < 0, "https refused");
    r = mk("http://:80/", 10, 5); CHECK(g_fn(&r, NULL) < 0, "empty host refused");
    r = mk("http://h:99999/", 10, 5); CHECK(g_fn(&r, NULL) < 0, "bad port refused");
    r = mk("http://h:/", 10, 5); CHECK(g_fn(&r, NULL) < 0, "empty port refused");
    reset(); send_ret = -2; r = mk("http://10.0.0.5/", 11, 5); g_fn(&r, NULL); run(5);
    CHECK(g_done == 0, "module busy on send: retried");
    send_ret = -99; reply = "HTTP/1.1 200 OK\r\n"; run(5);
    CHECK(g_done == 1 && g_st == 200, "completes after busy");

    printf("TOTAL FAIL = %d\n", fails);
    return fails != 0;
}