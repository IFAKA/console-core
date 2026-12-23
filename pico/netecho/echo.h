/* echo.h - the UDP echo service written only on include/svc_net.h. It runs on the Mac (build/netecho) and on the Pico 2 W (pico/netecho). */
#ifndef ECHO_H
#define ECHO_H
#include <stdint.h>
/* One pump: join if needed, open the port once up, echo every waiting packet to its sender. Returns the packets echoed. */
int echo_step(uint16_t port);
#endif
