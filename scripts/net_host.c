/* Compile the production IP/UDP stack against an in-memory Ethernet link. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* Let the guest ABI provide the wait-status macros. */
#undef WNOHANG
#undef WIFEXITED
#undef WEXITSTATUS
#undef WIFSIGNALED
#undef WTERMSIG
#include "../kernel/net.c"

static int connected, allocation_failure;
static uint32_t ticks;
static unsigned transmitted, received, remaining;
static uint8_t outgoing[554];
static unsigned outgoing_length;
static const uint8_t *incoming;
static unsigned incoming_length;

uint32_t timer_get_ticks(void) {
    return ticks;
}

void *kmalloc(size_t length) {
    return allocation_failure ? NULL : malloc(length);
}

void kfree(void *pointer) {
    free(pointer);
}

int ne2000_init(uint8_t address[6]) {
    const uint8_t local[] = {2, 0, 0, 0, 0, 1};
    memcpy(address, local, sizeof(local));
    return connected;
}

int ne2000_send(const uint8_t *frame, unsigned length) {
    assert(length <= sizeof(outgoing));
    if (!connected) {
        return 0;
    }
    transmitted++;
    outgoing_length = length;
    memcpy(outgoing, frame, length);
    return 1;
}

int ne2000_receive(uint8_t *frame, unsigned capacity) {
    if (!remaining) {
        return 0;
    }
    assert(incoming_length <= capacity);
    memcpy(frame, incoming, incoming_length);
    received++;
    remaining--;
    return (int)incoming_length;
}

static void inject(const uint8_t *frame, unsigned length) {
    incoming = frame;
    incoming_length = length;
    remaining = 1;
    net_poll();
    assert(!remaining);
}

/* Independent wire fixtures. The three-byte UDP payload exercises checksum
 * padding. Swapping the two addresses and ports preserves both checksums. */
static const uint8_t reply[] = {
    2, 0, 0, 0, 0, 1,  2, 0, 0, 0, 0, 2,  8, 6,
    0, 1, 8, 0, 6, 4, 0, 2,
    2, 0, 0, 0, 0, 2,  10, 77, 0, 2,
    2, 0, 0, 0, 0, 1,  10, 77, 0, 1
};

static const uint8_t udp_frame[] = {
    2, 0, 0, 0, 0, 1,  2, 0, 0, 0, 0, 2,  8, 0,
    0x45, 0, 0, 31, 0, 0, 0x40, 0, 64, 17, 0x26, 0x32,
    10, 77, 0, 2,  10, 77, 0, 1,
    0x17, 0xd4, 0x18, 0x38, 0, 11, 0xa9, 0x30,
    0, 255, 17
};

static void check_resolution(void) {
    struct udp_datagram packet = {
        .node = 2, .port = 6100, .size = 3, .data = {0, 255, 17}
    };
    assert(net_send(2, &packet) == SYSCALL_EBADF);
    ticks = UINT32_MAX - 10;
    inject(reply, sizeof(reply));  /* Unsolicited reply. */
    assert(net_send(1, &packet) == SYSCALL_EAGAIN);
    assert(transmitted == 1 && outgoing_length == 42);
    assert(outgoing[13] == 6 && outgoing[21] == 1 && outgoing[41] == 2);
    ticks += 24;
    assert(net_send(1, &packet) == SYSCALL_EAGAIN && transmitted == 1);
    ticks++;
    assert(net_send(1, &packet) == SYSCALL_EAGAIN && transmitted == 2);
    inject(reply, sizeof(reply));
    assert(net_send(1, &packet) == 3 && transmitted == 3);
    assert(outgoing_length == sizeof(udp_frame));
    assert(!memcmp(outgoing, udp_frame + 6, 6));
    assert(!memcmp(outgoing + 6, udp_frame, 6));
    assert(!memcmp(outgoing + 12, udp_frame + 12, 14));
    assert(!memcmp(outgoing + 26, udp_frame + 30, 4));
    assert(!memcmp(outgoing + 30, udp_frame + 26, 4));
    assert(!memcmp(outgoing + 34, udp_frame + 36, 2));
    assert(!memcmp(outgoing + 36, udp_frame + 34, 2));
    assert(!memcmp(outgoing + 38, udp_frame + 38, 7));
    connected = 0;
    assert(net_send(1, &packet) == SYSCALL_EIO);
    connected = 1;
    ticks += 6000;
    assert(net_send(1, &packet) == SYSCALL_EAGAIN && transmitted == 4);
}

static void check_delivery(void) {
    uint8_t frame[sizeof(udp_frame)];
    memcpy(frame, udp_frame, sizeof(frame));
    for (unsigned n = 1; n < sizeof(frame); n++) {
        inject(frame, n);
        assert(!net_peek(1));
    }
    frame[24] ^= 1;
    inject(frame, sizeof(frame));
    assert(!net_peek(1));
    frame[24] ^= 1;
    frame[44] ^= 1;
    inject(frame, sizeof(frame));
    assert(!net_peek(1));
    frame[44] ^= 1;

    for (unsigned seq = 0; seq < 3; seq++) {
        frame[42] = seq;
        frame[40] = 0xa9 - seq;
        inject(frame, sizeof(frame));
    }
    assert(!net_peek(2));
    for (unsigned seq = 0; seq < 2; seq++) {
        const struct udp_datagram *p = net_peek(1);
        assert(p && p->port == 6100 && p->node == 2 && p->size == 3);
        assert(p->data[0] == seq && p->data[1] == 255 && p->data[2] == 17);
        net_pop(1);
    }
    assert(!net_peek(1));  /* Overflow dropped the newest datagram. */
    inject(frame, sizeof(frame));
    assert(net_peek(1) && net_peek(1)->data[0] == 2);
    net_close(1);
    assert(net_bind(2, 6200) == 6200 && !net_peek(2));

    remaining = 5;
    received = 0;
    net_poll();
    assert(received == 4 && remaining == 1);
    net_poll();
    assert(received == 5 && remaining == 0);
    net_close(2);
}

int main(void) {
    assert(net_bind(1, 6200) == SYSCALL_ENODEV);
    connected = 1;
    allocation_failure = 1;
    assert(net_bind(1, 6200) == SYSCALL_ENOMEM);
    allocation_failure = 0;
    assert(net_bind(1, 6200) == 6200);
    assert(net_bind(2, 6200) == SYSCALL_EBUSY);
    assert(net_bind(1, 0) == SYSCALL_EBUSY);
    assert(net_bind(3, 0) == 49152 && net_bind(4, 0) == 49153);
    net_close(3);
    net_close(4);
    check_resolution();
    check_delivery();
    puts("NET_HOST_TEST_OK");
    return 0;
}
