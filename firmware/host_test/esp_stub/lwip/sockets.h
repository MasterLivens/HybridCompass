/* Minimal lwIP socket stand-in for host_test/ only: enough for gcc to type-check
 * hc_udp.c natively. Not a network stack - nothing here can actually send. */
#pragma once
#include <stdint.h>
#include <stddef.h>

typedef uint32_t in_addr_t;
typedef uint16_t in_port_t;
typedef int socklen_t;

struct in_addr { in_addr_t s_addr; };
struct sockaddr { uint16_t sa_family; char sa_data[14]; };
struct sockaddr_in {
    uint16_t sin_family;
    uint16_t sin_port;
    struct in_addr sin_addr;
    char sin_zero[8];
};

#define AF_INET        2
#define SOCK_DGRAM     2
#define IPPROTO_UDP    17
#define SOL_SOCKET     0xFFFF
#define SO_REUSEADDR   0x0004
#define INADDR_ANY     0u

int lwip_socket(int domain, int type, int protocol);
int lwip_bind(int s, const struct sockaddr *a, socklen_t len);
int lwip_sendto(int s, const void *buf, size_t len, int flags,
                const struct sockaddr *to, socklen_t tolen);
int lwip_recvfrom(int s, void *buf, size_t len, int flags,
                  struct sockaddr *from, socklen_t *fromlen);
int lwip_setsockopt(int s, int level, int optname, const void *optval, socklen_t optlen);
int lwip_close(int s);

uint16_t htons(uint16_t h);
uint16_t ntohs(uint16_t n);
uint32_t htonl(uint32_t h);
uint32_t ntohl(uint32_t n);
in_addr_t inet_addr(const char *cp);
char *inet_ntoa(struct in_addr in);
int inet_pton(int af, const char *src, void *dst);

#define SO_SNDTIMEO      0x1005
#define setsockopt       lwip_setsockopt
struct timeval { long tv_sec; long tv_usec; };
