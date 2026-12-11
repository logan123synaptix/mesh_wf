#ifndef STUB_W6X_API_H
#define STUB_W6X_API_H
#include <stdint.h>
#include <stddef.h>
#include <sys/types.h>
typedef enum { W6X_STATUS_OK = 0, W6X_STATUS_ERROR = 1 } W6X_Status_t;
#define AF_INET 2
#define SOCK_STREAM 1
#define IPPROTO_TCP 6
#define SOL_SOCKET 1
#define TCP_NODELAY 1
#define SO_RCVTIMEO 2
#define PP_HTONS(x) ((uint16_t)((((x) & 0xffU) << 8) | (((x) >> 8) & 0xffU)))
typedef uint32_t socklen_t;
struct in_addr_s { uint32_t s_addr; };
struct sockaddr { uint16_t sa_family; char data[14]; };
struct sockaddr_in { uint16_t sin_family; uint16_t sin_port; struct in_addr_s sin_addr; };
int32_t W6X_Net_Inet_pton(int family, const char *src, void *dst);
W6X_Status_t W6X_Net_ResolveHostAddress(const char *location, uint8_t ip[4]);
int32_t W6X_Net_Socket(int32_t f, int32_t t, int32_t p);
int32_t W6X_Net_Setsockopt(int32_t s, int32_t lvl, int32_t opt, const void *v, socklen_t l);
int32_t W6X_Net_Connect(int32_t s, const struct sockaddr *a, socklen_t l);
ssize_t W6X_Net_Send(int32_t s, const void *b, size_t n, int32_t f);
ssize_t W6X_Net_Recv(int32_t s, void *b, size_t n, int32_t f);
int32_t W6X_Net_Close(int32_t s);
uint32_t test_tick(void);   /* defined by the test, used through SX_HTTP_TICK */
#endif