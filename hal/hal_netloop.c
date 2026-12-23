/*
 * hal_netloop.c - check of the network service on the Mac (hal/svc_net_bsd.c): the echo service of pico/netecho/echo.c (the same code the
 * board runs) listens on a port; a second socket sends it packets and reads the echoes. Also: join is up at once, own IP, packets bigger
 * than NET_PKT_MAX are refused, the receive path returns nothing when empty, the packets arrive whole and in order, and a broadcast is sent.
 * The sender is a plain BSD socket so it is independent of the code under test.
 *
 * usage: build/netloop        exit 1 on a failure
 */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#include "svc_net.h"
#include "../pico/netecho/echo.h"

static int fails;
static void check(int ok, const char *what) { if (!ok) { printf("FAIL: %s\n", what); fails++; } }

int main(void)
{
    const uint16_t port = 19000;
    check(svc_net_status() == NET_UP, "the Mac is up at once");
    check(svc_net_ip() != 0, "own IP is known");
    check(!svc_net_send(NET_IP(127, 0, 0, 1), port, "x", 1), "send before open is refused");
    check(echo_step(port) == 0, "nothing waiting: nothing echoed");

    int s = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in to = {0}, from;
    to.sin_family = AF_INET; to.sin_port = htons(port); to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int ok = 1, echoed = 0;
    for (int i = 0; i < 100; i++) {
        uint8_t p[200], q[NET_PKT_MAX];
        int len = 1 + i * 2;
        for (int k = 0; k < len; k++) p[k] = (uint8_t)(i * 31 + k);
        sendto(s, p, (size_t)len, 0, (struct sockaddr *)&to, sizeof to);
        for (int tries = 0; tries < 200 && echoed <= i; tries++) { echoed += echo_step(port); usleep(100); }
        fd_set fs; FD_ZERO(&fs); FD_SET(s, &fs);
        struct timeval tv = {1, 0};
        if (select(s + 1, &fs, NULL, NULL, &tv) <= 0) { ok = 0; break; }
        socklen_t fl = sizeof from;
        ssize_t n = recvfrom(s, q, sizeof q, 0, (struct sockaddr *)&from, &fl);
        if (n != len || memcmp(p, q, (size_t)len)) { ok = 0; break; }
    }
    check(ok && echoed == 100, "100 packets (1..199 bytes) came back whole, in order");
    printf("loopback: %d packets echoed through svc_net\n", echoed);

    uint8_t big[NET_PKT_MAX + 1] = {0};
    check(!svc_net_send(NET_IP(127, 0, 0, 1), port, big, sizeof big), "a packet over NET_PKT_MAX is refused");
    check(svc_net_broadcast(port + 1, "hi", 2), "broadcast is sent");
    check(svc_net_dropped() == 0, "nothing dropped");
    close(s);
    printf(fails ? "netloop: %d FAILED\n" : "netloop: all checks passed\n", fails);
    return fails != 0;
}
