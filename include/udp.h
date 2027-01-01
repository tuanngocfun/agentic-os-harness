#ifndef UDP_H
#define UDP_H

#include <stdint.h>

#define UDP_MAX_DATA 512u

/* Node N is 10.77.0.N on the directly attached Ethernet. */
struct udp_datagram {
    uint32_t node;
    uint32_t port;
    uint32_t size;
    uint8_t data[UDP_MAX_DATA];
};

#endif
