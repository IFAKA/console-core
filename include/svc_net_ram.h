/* svc_net_ram.h - RAM the network service takes on the board (measured: PICO.md "The network service"). The Mac host reports it too. */
#ifndef SVC_NET_RAM_H
#define SVC_NET_RAM_H
#define SVC_NET_RAM_BYTES 24576   /* cyw43 + lwIP + the 12-slot receive ring: 29,288 B data+bss of the netecho board build, minus 5,580 B without WiFi */
#endif
