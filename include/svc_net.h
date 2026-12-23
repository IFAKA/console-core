/*
 * svc_net.h - the network service: UDP over WiFi, for games that play together (SHOOTER). Optional, like services.h:
 * a host without it links svc_net_none.c (status NET_OFF, every call fails or returns 0), so the game must still start.
 *
 * One socket (one local port) per game. Packets are datagrams of at most NET_PKT_MAX bytes; UDP loses and reorders,
 * so the game numbers its own messages. Call svc_net_join() once, then svc_net_status() or svc_net_poll() every frame.
 *
 * Board (pico/net_pico.c): the Pico 2 W's radio as a WiFi client (cyw43 + lwIP, lwIP runs on its own timer and IRQ, so a
 * packet is queued the moment it arrives). Power save is off: a sleeping radio adds tens of ms. The network name and
 * password are read at BUILD time from the environment (WIFI_SSID, WIFI_PASS) and are never stored in git.
 * Mac (hal/svc_net_bsd.c): BSD sockets; the Mac is "joined" at once.
 */
#ifndef SVC_NET_H
#define SVC_NET_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NET_PKT_MAX   512          /* bytes of a datagram the service carries (bigger ones are refused / cut) */
#define NET_RXQ       12           /* packets kept waiting for the game; when full the oldest is dropped */
#define NET_IP(a, b, c, d) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (uint32_t)(d))   /* an address as a number: a.b.c.d */

enum { NET_OFF = 0, NET_JOINING = 1, NET_UP = 2, NET_FAILED = 3 };

void     svc_net_join(void);                         /* start joining (does not wait); retries by itself after a failure */
int      svc_net_status(void);                       /* NET_*; also pumps the join state (call once a frame) */
void     svc_net_poll(void);                         /* the same pump without the answer */
uint32_t svc_net_ip(void);                           /* own address (NET_IP), 0 when not up */
bool     svc_net_open(uint16_t port);                /* bind the game's one socket; port 0 = any. False if not up or taken */
bool     svc_net_send(uint32_t ip, uint16_t port, const void *p, int n);
bool     svc_net_broadcast(uint16_t port, const void *p, int n);   /* to every machine on the local network */
/* The next waiting packet into buf (at most max bytes; a longer one is cut). Returns its length, 0 = none waiting. */
int      svc_net_recv(void *buf, int max, uint32_t *from_ip, uint16_t *from_port);
/* RAM the service takes (the RAM report adds it): on the Mac the board's figure, so --ram-check counts it too. */
size_t   svc_net_ram(void);
int      svc_net_why(void);                          /* why the last join failed: 1 radio did not start, 2 no network name in the build, 3 no answer, 4 wrong password, 5 network not found; 0 none */
uint32_t svc_net_dropped(void);                      /* packets dropped because the game did not read them in time */

#endif
