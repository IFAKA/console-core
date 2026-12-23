// netping.c - WiFi echo for latency tests. Joins WiFi (station), power save off, echoes every UDP packet
// on port 9000 back to its sender, prints "IP a.b.c.d" over USB serial every 2 s, blinks the LED once joined.
// Background mode (lwIP runs on its own IRQ/timer): the main loop only prints and blinks, so the
// echo path has no polling delay. NETPING_NOWIFI: same program with no WiFi stack (RAM comparison).
#include <stdio.h>
#include "pico/stdlib.h"
#ifndef NETPING_NOWIFI
#include "pico/cyw43_arch.h"
#include "lwip/udp.h"
#include "lwip/netif.h"

static void on_packet(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port) {
    (void)arg;
    udp_sendto(pcb, p, addr, port);   // straight back, same payload
    pbuf_free(p);
}
#endif

int main(void) {
    stdio_init_all();
#ifdef NETPING_NOWIFI
    while (1) { printf("NOWIFI\n"); sleep_ms(2000); }
#else
    if (cyw43_arch_init()) { while (1) { printf("ERR init\n"); sleep_ms(2000); } }
    cyw43_arch_enable_sta_mode();
    cyw43_wifi_pm(&cyw43_state, CYW43_NONE_PM);   // power save off: sleeping radio adds 10s of ms
    bool up = false;
    struct udp_pcb *pcb = NULL;
    absolute_time_t next = get_absolute_time();
    for (int led = 0;; led ^= 1) {
        if (!up) {
            printf("joining...\n");
            if (cyw43_arch_wifi_connect_timeout_ms(WIFI_SSID, WIFI_PASS, CYW43_AUTH_WPA2_AES_PSK, 20000) == 0) {
                cyw43_wifi_pm(&cyw43_state, CYW43_NONE_PM);
                cyw43_arch_lwip_begin();
                pcb = udp_new();
                udp_bind(pcb, IP_ANY_TYPE, 9000);
                udp_recv(pcb, on_packet, NULL);
                cyw43_arch_lwip_end();
                up = true;
            } else { printf("join failed, retry\n"); continue; }
        }
        cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, led);
        if (absolute_time_diff_us(get_absolute_time(), next) <= 0) {
            printf("IP %s\n", ip4addr_ntoa(netif_ip4_addr(netif_default)));
            next = make_timeout_time_ms(2000);
        }
        sleep_ms(500);
    }
#endif
}
