/* svc_net_none.c - the network service of a host that has none (include/svc_net.h): status NET_OFF, nothing sent or received. */
#include "svc_net.h"
void     svc_net_join(void) {}
int      svc_net_status(void) { return NET_OFF; }
void     svc_net_poll(void) {}
uint32_t svc_net_ip(void) { return 0; }
bool     svc_net_open(uint16_t port) { (void)port; return false; }
bool     svc_net_send(uint32_t ip, uint16_t port, const void *p, int n) { (void)ip; (void)port; (void)p; (void)n; return false; }
bool     svc_net_broadcast(uint16_t port, const void *p, int n) { (void)port; (void)p; (void)n; return false; }
int      svc_net_recv(void *buf, int max, uint32_t *from_ip, uint16_t *from_port) { (void)buf; (void)max; (void)from_ip; (void)from_port; return 0; }
size_t   svc_net_ram(void) { return 0; }
int      svc_net_why(void) { return 0; }
uint32_t svc_net_dropped(void) { return 0; }
