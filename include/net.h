#ifndef NET_H
#define NET_H

#include <stdint.h>
#include "udp.h"

uint32_t net_node(void);
uint32_t net_bind(uint32_t pid, uint32_t port);
void net_close(uint32_t pid);
uint32_t net_send(uint32_t pid, const struct udp_datagram *packet);
int net_bound(uint32_t pid);
const struct udp_datagram *net_peek(uint32_t pid);
void net_pop(uint32_t pid);
void net_poll(void);

#endif
