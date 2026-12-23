/* main.c - board test of the network service: joins WiFi through svc_net, echoes UDP on port 9000 (echo.c), prints the IP and
 * the counters over USB serial every 2 s. Run pico/netping/ping.py against it. */
#include <stdio.h>
#include "pico/stdlib.h"
#include "svc_net.h"
#include "echo.h"

int main(void)
{
    stdio_init_all();
    uint32_t next = time_us_32(), echoed = 0;
    for (;;) {
        echoed += (uint32_t)echo_step(9000);                 /* the game's loop would do this once a frame */
        if ((int32_t)(time_us_32() - next) >= 0) {
            uint32_t ip = svc_net_ip();
            printf("IP %u.%u.%u.%u status %d echoed %u dropped %u why %d\n", (unsigned)(ip >> 24), (unsigned)((ip >> 16) & 255), (unsigned)((ip >> 8) & 255), (unsigned)(ip & 255),
                   svc_net_status(), (unsigned)echoed, (unsigned)svc_net_dropped(), svc_net_why());
            next += 2000000u;
        }
        sleep_ms(1);
    }
}
