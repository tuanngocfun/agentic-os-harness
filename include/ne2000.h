#ifndef NE2000_H
#define NE2000_H
#include <stdint.h>

/* One QEMU ISA NE2000 at 0x300. The caller serializes all port accesses. */
int ne2000_init(uint8_t mac[6]);
int ne2000_send(const uint8_t *frame, unsigned length);
/* Returns 0 for an empty ring, -1 for a dropped packet, otherwise bytes. */
int ne2000_receive(uint8_t *frame, unsigned capacity);

#endif
