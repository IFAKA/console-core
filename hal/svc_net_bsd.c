/*
 * svc_net_bsd.c - the network service (include/svc_net.h) on the Mac or Linux: one non-blocking UDP socket.
 * Link it into a game's SDL build that uses svc_net; build/netloop checks it with a loopback send and receive.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "svc_net.h"
#include "svc_net_ram.h"

static int      sock = -1;
static uint32_t dropped;                                   /* (the OS queue drops for us on the Mac; counted when a packet is cut) */

void     svc_net_join(void) {}
int      svc_net_status(void) { return NET_UP; }
void     svc_net_poll(void) {}
size_t   svc_net_ram(void) { return SVC_NET_RAM_BYTES; }
int      svc_net_why(void) { return 0; }
uint32_t svc_net_dropped(void) { return dropped; }

uint32_t svc_net_ip(void)
{
    int s = socket(AF_INET, SOCK_DGRAM, 0);                /* "connect" a UDP socket sends nothing; it only picks the route */
    uint32_t ip = NET_IP(127, 0, 0, 1);
    struct sockaddr_in to = {0}, me = {0};
    socklen_t ml = sizeof me;
    to.sin_family = AF_INET; to.sin_port = htons(9); to.sin_addr.s_addr = htonl(NET_IP(192, 0, 2, 1));
    if (s >= 0 && connect(s, (struct sockaddr *)&to, sizeof to) == 0 && getsockname(s, (struct sockaddr *)&me, &ml) == 0) ip = ntohl(me.sin_addr.s_addr);
    if (s >= 0) close(s);
    return ip;
}

bool svc_net_open(uint16_t port)
{
    if (sock >= 0) close(sock);
    sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) return false;
    int on = 1;
    setsockopt(sock, SOL_SOCKET, SO_BROADCAST, &on, sizeof on);
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET; a.sin_port = htons(port); a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(sock, (struct sockaddr *)&a, sizeof a) != 0) { close(sock); sock = -1; return false; }
    fcntl(sock, F_SETFL, fcntl(sock, F_GETFL, 0) | O_NONBLOCK);
    return true;
}

static bool send_to(uint32_t ip, uint16_t port, const void *p, int n)
{
    if (sock < 0 || n <= 0 || n > NET_PKT_MAX) return false;
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET; a.sin_port = htons(port); a.sin_addr.s_addr = htonl(ip);
    return sendto(sock, p, (size_t)n, 0, (struct sockaddr *)&a, sizeof a) == n;
}
bool svc_net_send(uint32_t ip, uint16_t port, const void *p, int n) { return send_to(ip, port, p, n); }
bool svc_net_broadcast(uint16_t port, const void *p, int n) { return send_to(0xffffffffu, port, p, n); }

int svc_net_recv(void *buf, int max, uint32_t *from_ip, uint16_t *from_port)
{
    if (sock < 0) return 0;
    uint8_t tmp[NET_PKT_MAX + 1];
    struct sockaddr_in a;
    socklen_t al = sizeof a;
    ssize_t n = recvfrom(sock, tmp, sizeof tmp, 0, (struct sockaddr *)&a, &al);
    if (n <= 0) return 0;
    if (n > NET_PKT_MAX) { dropped++; return 0; }
    if (n > max) n = max;
    memcpy(buf, tmp, (size_t)n);
    if (from_ip) *from_ip = ntohl(a.sin_addr.s_addr);
    if (from_port) *from_port = ntohs(a.sin_port);
    return (int)n;
}
