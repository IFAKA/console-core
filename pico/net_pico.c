/*
 * net_pico.c - the network service (include/svc_net.h) on the Pico 2 W: cyw43 + lwIP in the SDK's "threadsafe background"
 * mode. lwIP runs on its own timer and IRQ, so an arriving packet is queued at once and the game's loop has no polling delay.
 * Power save is off (a sleeping radio adds tens of ms). WIFI_SSID / WIFI_PASS are compiled in from the build's environment
 * (pico/board.cmake) and are never in git.
 *
 * Receive path: the lwIP callback copies each datagram into a ring of NET_RXQ slots (a single producer, the callback, and a
 * single consumer, the game); when the ring is full the oldest packet is dropped and counted. Send: one pbuf copy.
 */
#include <string.h>
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "hardware/sync.h"
#include "lwip/udp.h"
#include "lwip/netif.h"
#include "svc_net.h"

#ifndef NET_SSID
#define NET_SSID ""
#endif
#ifndef NET_PASS
#define NET_PASS ""
#endif

typedef struct { uint32_t ip; uint16_t port, len; uint8_t data[NET_PKT_MAX]; } slot_t;

static slot_t           rxq[NET_RXQ];
static volatile uint32_t rx_wr, rx_rd;                      /* counts, not indexes */
static volatile uint32_t dropped;
static struct udp_pcb   *pcb;
static int              state = NET_OFF;
static bool             inited;
static uint32_t         retry_at;
static int              why;

static void on_packet(void *arg, struct udp_pcb *p, struct pbuf *b, const ip_addr_t *addr, u16_t port)
{
    (void)arg; (void)p;
    if (rx_wr - rx_rd >= NET_RXQ) { rx_rd++; dropped++; }   /* full: the oldest goes (the game only needs the newest state) */
    slot_t *s = &rxq[rx_wr % NET_RXQ];
    s->len = (uint16_t)(b->tot_len > NET_PKT_MAX ? NET_PKT_MAX : b->tot_len);
    pbuf_copy_partial(b, s->data, s->len, 0);
    s->ip = ntohl(ip4_addr_get_u32(ip_2_ip4(addr)));
    s->port = port;
    __dmb();
    rx_wr++;
    pbuf_free(b);
}

static void begin_connect(void)
{
    if (!NET_SSID[0]) { state = NET_FAILED; why = 2; return; }
    cyw43_wifi_pm(&cyw43_state, CYW43_NONE_PM);
    int r = cyw43_arch_wifi_connect_async(NET_SSID, NET_PASS, CYW43_AUTH_WPA2_AES_PSK);
    state = r == 0 ? NET_JOINING : NET_FAILED;
    if (state == NET_FAILED) retry_at = time_us_32() + 3000000u;
}

void svc_net_join(void)
{
    if (inited) return;
    if (cyw43_arch_init()) { state = NET_FAILED; why = 1; return; }
    inited = true;
    cyw43_arch_enable_sta_mode();
    begin_connect();
}

void svc_net_poll(void)
{
    if (!inited) return;
    int link = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
    if (link == CYW43_LINK_UP) {
        if (state != NET_UP) { cyw43_wifi_pm(&cyw43_state, CYW43_NONE_PM); state = NET_UP; }
    } else if (link < 0) {
        why = link == CYW43_LINK_BADAUTH ? 4 : link == CYW43_LINK_NONET ? 5 : 3;                                   /* failed, no network, bad auth: try again after 3 s */
        if (state != NET_FAILED) { state = NET_FAILED; retry_at = time_us_32() + 3000000u; }
        if ((int32_t)(time_us_32() - retry_at) >= 0) begin_connect();
    } else if (state == NET_UP) {                            /* the link dropped */
        state = NET_JOINING;
    }
}

int svc_net_status(void) { svc_net_poll(); return state; }

uint32_t svc_net_ip(void)
{
    if (state != NET_UP || !netif_default) return 0;
    return ntohl(ip4_addr_get_u32(netif_ip4_addr(netif_default)));
}

bool svc_net_open(uint16_t port)
{
    if (state != NET_UP) return false;
    bool ok = false;
    cyw43_arch_lwip_begin();
    if (pcb) { udp_remove(pcb); pcb = NULL; }
    pcb = udp_new();
    if (pcb) {
        ip_set_option(pcb, SOF_BROADCAST);
        if (udp_bind(pcb, IP_ANY_TYPE, port) == ERR_OK) { udp_recv(pcb, on_packet, NULL); ok = true; }
        else { udp_remove(pcb); pcb = NULL; }
    }
    cyw43_arch_lwip_end();
    rx_rd = rx_wr;
    return ok;
}

static bool send_to(const ip_addr_t *to, uint16_t port, const void *p, int n)
{
    if (!pcb || state != NET_UP || n <= 0 || n > NET_PKT_MAX) return false;
    bool ok = false;
    cyw43_arch_lwip_begin();
    struct pbuf *b = pbuf_alloc(PBUF_TRANSPORT, (u16_t)n, PBUF_RAM);
    if (b) { memcpy(b->payload, p, (size_t)n); ok = udp_sendto(pcb, b, to, port) == ERR_OK; pbuf_free(b); }
    cyw43_arch_lwip_end();
    return ok;
}

bool svc_net_send(uint32_t ip, uint16_t port, const void *p, int n)
{
    ip_addr_t to;
    IP_ADDR4(&to, ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255);
    return send_to(&to, port, p, n);
}

bool svc_net_broadcast(uint16_t port, const void *p, int n) { return send_to(IP_ADDR_BROADCAST, port, p, n); }

int svc_net_recv(void *buf, int max, uint32_t *from_ip, uint16_t *from_port)
{
    if (rx_wr == rx_rd) return 0;
    __dmb();
    slot_t *s = &rxq[rx_rd % NET_RXQ];
    int n = s->len < max ? s->len : max;
    memcpy(buf, s->data, (size_t)n);
    if (from_ip) *from_ip = s->ip;
    if (from_port) *from_port = s->port;
    rx_rd++;
    return n;
}

size_t   svc_net_ram(void) { return 0; }                     /* the linker counts the real figure (PICO.md) */
int      svc_net_why(void) { return why; }
uint32_t svc_net_dropped(void) { return dropped; }
