// lwIP settings for the network service (pico/net_pico.c): no OS, UDP only, small pools (12 x 640 B: a 1500 B frame chains three).
#ifndef LWIPOPTS_H
#define LWIPOPTS_H
#define NO_SYS 1
#define LWIP_SOCKET 0
#define LWIP_NETCONN 0
#define MEM_LIBC_MALLOC 0
#define MEM_ALIGNMENT 4
#define MEM_SIZE 4000
#define MEMP_NUM_TCP_SEG 4
#define MEMP_NUM_ARP_QUEUE 4
#define PBUF_POOL_SIZE 12
#define PBUF_POOL_BUFSIZE 640
#define LWIP_ARP 1
#define LWIP_ETHERNET 1
#define LWIP_ICMP 1
#define LWIP_RAW 0
#define LWIP_UDP 1
#define LWIP_TCP 0
#define LWIP_DHCP 1
#define LWIP_IPV4 1
#define LWIP_NETIF_HOSTNAME 1
#define LWIP_NETIF_STATUS_CALLBACK 1
#define LWIP_NETIF_LINK_CALLBACK 1
#define LWIP_CHKSUM_ALGORITHM 3
#define LWIP_DNS 0
#define LWIP_STATS 0
#define LWIP_PROVIDE_ERRNO 1
#endif
