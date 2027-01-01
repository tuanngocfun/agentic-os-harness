/* Directly connected 10.77.0.0/24. The timer and system calls run
 * with interrupts off. No forwarding, IP options or fragmentation. */
#include "net.h"
#include "ne2000.h"
#include "allocator.h"
#include "string.h"
#include "syscall.h"
#include "timer.h"

enum { ETH = 14, IP = 20, UDP = 8, HEAD = ETH + IP + UDP, QUEUE = 2 };
static uint8_t mac[6];
static const uint8_t subnet[] = {10, 77, 0};
static int online;
static struct neighbor {
    uint8_t mac[6], node, resolved;
    uint32_t since;
} neighbors[8];

struct endpoint {
    struct endpoint *next;
    uint32_t pid, port, head, count;
    struct udp_datagram packets[QUEUE];
};
static struct endpoint *ports;

static uint16_t get16(const uint8_t *p) {
    return (uint16_t)((p[0] << 8) | p[1]);
}

static void put16(uint8_t *p, uint16_t n) {
    p[0] = n >> 8;
    p[1] = n;
}

static void put_ip(uint8_t *p, uint8_t node) {
    memcpy(p, subnet, 3);
    p[3] = node;
}

static int on_lan(const uint8_t *ip) {
    return !memcmp(ip, subnet, 3) && ip[3] && ip[3] < 255;
}

static uint16_t checksum(const uint8_t *p, unsigned length, uint32_t sum) {
    while (length >= 2) {
        sum += get16(p);
        p += 2;
        length -= 2;
    }
    if (length) {
        sum += (uint32_t)*p << 8;
    }
    while (sum >> 16) {
        sum = (sum & 0xffffu) + (sum >> 16);
    }
    return (uint16_t)~sum;
}

static uint16_t udp_checksum(const uint8_t *ip, unsigned size) {
    uint32_t pseudo = 17 + size;
    for (unsigned i = 12; i < 20; i += 2) {
        pseudo += get16(ip + i);
    }
    return checksum(ip + IP, size, pseudo);
}

static struct endpoint *find_port(uint32_t port) {
    for (struct endpoint *p = ports; p; p = p->next) {
        if (p->port == port) {
            return p;
        }
    }
    return NULL;
}

static struct endpoint *owner(uint32_t pid) {
    for (struct endpoint *p = ports; p; p = p->next) {
        if (p->pid == pid) {
            return p;
        }
    }
    return NULL;
}

uint32_t net_node(void) {
    if (!online) {
        online = ne2000_init(mac);
    }
    return online ? mac[5] : SYSCALL_ENODEV;
}

uint32_t net_bind(uint32_t pid, uint32_t port) {
    if (port && (port < 1024 || port > 65535)) {
        return SYSCALL_EINVAL;
    }
    if (net_node() == SYSCALL_ENODEV) {
        return SYSCALL_ENODEV;
    }
    if (owner(pid) || find_port(port)) {
        return SYSCALL_EBUSY;
    }
    if (!port) {
        port = 49152;
        while (find_port(port)) {
            port++;
        }
    }
    struct endpoint *p = kmalloc(sizeof(*p));
    if (!p) {
        return SYSCALL_ENOMEM;
    }
    p->head = p->count = 0;
    p->pid = pid;
    p->port = port;
    p->next = ports;
    ports = p;
    return port;
}

void net_close(uint32_t pid) {
    for (struct endpoint **slot = &ports; *slot; slot = &(*slot)->next) {
        struct endpoint *p = *slot;
        if (p->pid == pid) {
            *slot = p->next;
            kfree(p);
            return;
        }
    }
}

static int send_arp(uint8_t node, const uint8_t *peer) {
    uint8_t frame[ETH + 28] = {0};
    uint8_t *arp = frame + ETH;
    if (peer) {
        memcpy(frame, peer, 6);
        memcpy(arp + 18, peer, 6);
    } else {
        memset(frame, 255, 6);
    }
    memcpy(frame + 6, mac, 6);
    put16(frame + 12, 0x0806);
    put16(arp, 1);
    put16(arp + 2, 0x0800);
    arp[4] = 6;
    arp[5] = 4;
    put16(arp + 6, peer ? 2 : 1);
    memcpy(arp + 8, mac, 6);
    put_ip(arp + 14, mac[5]);
    put_ip(arp + 24, node);
    return ne2000_send(frame, sizeof(frame));
}

static void receive_arp(const uint8_t *frame) {
    const uint8_t *arp = frame + ETH;
    uint8_t node = arp[17];
    unsigned op = get16(arp + 6);
    if (get16(arp) != 1 || get16(arp + 2) != 0x0800 ||
        arp[4] != 6 || arp[5] != 4 || !on_lan(arp + 14) ||
        node == mac[5] || !on_lan(arp + 24) || arp[27] != mac[5] ||
        memcmp(frame + 6, arp + 8, 6)) {
        return;
    }
    struct neighbor *n = &neighbors[node % 8];
    if (op == 1) {
        send_arp(node, arp + 8);
    } else if (op != 2 || n->node != node || n->resolved ||
               memcmp(arp + 18, mac, 6) || memcmp(frame, mac, 6)) {
        return;
    }
    n->node = node;
    n->resolved = 1;
    n->since = timer_get_ticks();
    memcpy(n->mac, arp + 8, 6);
}

uint32_t net_send(uint32_t pid, const struct udp_datagram *packet) {
    struct endpoint *p = owner(pid);
    if (!p) {
        return SYSCALL_EBADF;
    }
    if (!packet->node || packet->node >= 255 || packet->node == mac[5] ||
        packet->port < 1024 || packet->port > 65535 || packet->size > UDP_MAX_DATA) {
        return SYSCALL_EINVAL;
    }
    struct neighbor *n = &neighbors[packet->node % 8];
    uint32_t now = timer_get_ticks();
    if (n->node != packet->node || !n->resolved || now - n->since >= 6000) {
        /* Reissue at most every 250 ms for the same pending neighbor. */
        if (n->node != packet->node || now - n->since >= 25) {
            if (!send_arp(packet->node, NULL)) {
                return SYSCALL_EIO;
            }
            n->node = packet->node;
            n->since = now;
            n->resolved = 0;
        }
        return SYSCALL_EAGAIN;
    }
    uint8_t frame[HEAD + UDP_MAX_DATA];
    uint8_t *ip = frame + ETH;
    uint8_t *udp = ip + IP;
    memcpy(frame, n->mac, 6);
    memcpy(frame + 6, mac, 6);
    put16(frame + 12, 0x0800);
    memset(ip, 0, IP);
    ip[0] = 0x45;
    put16(ip + 2, IP + UDP + packet->size);
    ip[6] = 0x40;
    ip[8] = 64;
    ip[9] = 17;
    put_ip(ip + 12, mac[5]);
    put_ip(ip + 16, packet->node);
    put16(ip + 10, checksum(ip, IP, 0));
    put16(udp, p->port);
    put16(udp + 2, packet->port);
    put16(udp + 4, UDP + packet->size);
    put16(udp + 6, 0);
    memcpy(udp + UDP, packet->data, packet->size);
    uint16_t sum = udp_checksum(ip, UDP + packet->size);
    put16(udp + 6, sum ? sum : 0xffff);
    return ne2000_send(frame, HEAD + packet->size) ? packet->size : SYSCALL_EIO;
}

static void receive_udp(const uint8_t *frame, unsigned length) {
    const uint8_t *ip = frame + ETH;
    const uint8_t *udp = ip + IP;
    unsigned size = get16(udp + 4);
    if (memcmp(frame, mac, 6) || ip[0] != 0x45 || !ip[8] || ip[9] != 17 ||
        (get16(ip + 6) & 0xbfff) || !on_lan(ip + 12) || !on_lan(ip + 16) ||
        ip[15] == mac[5] || ip[19] != mac[5] || checksum(ip, IP, 0) ||
        size < UDP || size > UDP + UDP_MAX_DATA || ETH + IP + size > length ||
        get16(ip + 2) != IP + size || !get16(udp + 6) || udp_checksum(ip, size)) {
        return;
    }
    struct endpoint *p = find_port(get16(udp + 2));
    if (!p || p->count == QUEUE) {
        return;
    }
    struct udp_datagram *packet = &p->packets[(p->head + p->count) % QUEUE];
    packet->node = ip[15];
    packet->port = get16(udp);
    packet->size = size - UDP;
    memcpy(packet->data, udp + UDP, packet->size);
    p->count++;
}

static void receive_frames(void) {
    /* Fixed per-tick work even if traffic fills the device ring. */
    uint8_t frame[HEAD + UDP_MAX_DATA];
    for (int i = 0; i < 4; i++) {
        int length = ne2000_receive(frame, sizeof(frame));
        if (!length) {
            break;
        }
        if (length < HEAD || (frame[6] & 1)) {
            continue;
        }
        if (get16(frame + 12) == 0x0806) {
            receive_arp(frame);
        } else if (get16(frame + 12) == 0x0800) {
            receive_udp(frame, length);
        }
    }
}

void net_poll(void) {
    if (online) {
        receive_frames();
    }
}

int net_bound(uint32_t pid) {
    return owner(pid) != NULL;
}

const struct udp_datagram *net_peek(uint32_t pid) {
    struct endpoint *p = owner(pid);
    return p && p->count ? &p->packets[p->head] : NULL;
}

void net_pop(uint32_t pid) {
    struct endpoint *p = owner(pid);
    if (p && p->count) {
        p->head = (p->head + 1) % QUEUE;
        p->count--;
    }
}
