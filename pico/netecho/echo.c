/* echo.c - see echo.h. The same code is the board's test firmware and the Mac's loopback check. */
#include "svc_net.h"
#include "echo.h"

int echo_step(uint16_t port)
{
    static int opened;
    static int joined;
    if (!joined) { svc_net_join(); joined = 1; }
    if (svc_net_status() != NET_UP) { opened = 0; return 0; }
    if (!opened) { if (!svc_net_open(port)) return 0; opened = 1; }
    int n = 0;
    uint8_t buf[NET_PKT_MAX];
    uint32_t ip;
    uint16_t pt;
    for (int len; (len = svc_net_recv(buf, sizeof buf, &ip, &pt)) > 0; n++) svc_net_send(ip, pt, buf, len);
    return n;
}
