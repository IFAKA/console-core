// lwIP settings for the echo test: no OS, UDP only, small pools.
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
#define PBUF_POOL_SIZE 16
#define PBUF_POOL_BUFSIZE 1000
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
