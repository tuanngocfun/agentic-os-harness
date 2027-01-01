#include "ulib.h"

static int fail(int status) {
    if ((uint32_t)status == SYSCALL_EBUSY) {
        fprintf(STDERR, "udp: port in use\n");
    } else if ((uint32_t)status == SYSCALL_E2BIG) {
        fprintf(STDERR, "udp: message exceeds %u bytes\n", UDP_MAX_DATA);
    } else if ((uint32_t)status == SYSCALL_EAGAIN) {
        fprintf(STDERR, "udp: timeout\n");
    } else {
        fprintf(STDERR, "udp: %s\n", error_text(status));
    }
    return 1;
}

static int transfer(struct udp_datagram *msg, int send) {
    for (int i = 0; i < (send ? 100 : 1500); i++) {
        int status = send ? udp_send(msg) : udp_recv(msg);
        if ((uint32_t)status != SYSCALL_EAGAIN) {
            return status;
        }
        sleep_ms(20);
    }
    return (int)SYSCALL_EAGAIN;
}

int main(int argc, char **argv) {
    struct udp_datagram msg = {0};
    int node = udp_node();
    if (node < 0) {
        return fail(node);
    }
    if (argc == 1) {
        printf("10.77.0.%u\n", node);
        return 0;
    }
    uint32_t port;
    int reply = !strcmp(argv[1], "echo");
    if (argc == 3 && (reply || !strcmp(argv[1], "recv")) &&
        parse_uint(argv[2], &port) && port) {
        int status = udp_bind(port);
        if (status < 0) {
            return fail(status);
        }
        fprintf(STDERR, "listening on %u\n", port);
        status = transfer(&msg, 0);
        if (status < 0) {
            return fail(status);
        }
        if (reply) {
            status = transfer(&msg, 1);
        } else {
            status = write_all(STDOUT, msg.data, msg.size);
        }
        return status < 0 ? fail(status) : 0;
    }
    int ask = !strcmp(argv[1], "ask");
    if ((argc == 4 || argc == 5) && (ask || !strcmp(argv[1], "send")) &&
        parse_uint(argv[2], &msg.node) && parse_uint(argv[3], &msg.port)) {
        if (argc == 5) {
            msg.size = strlen(argv[4]);
            if (msg.size > UDP_MAX_DATA) {
                return fail((int)SYSCALL_E2BIG);
            }
            memcpy(msg.data, argv[4], msg.size);
        } else {
            /* Read through EOF. Refuse a longer input instead of truncating. */
            uint8_t extra;
            for (;;) {
                unsigned left = UDP_MAX_DATA - msg.size;
                int n = read(STDIN, left ? msg.data + msg.size : &extra, left ? left : 1);
                if (n < 0) {
                    return fail(n);
                }
                if (!n) {
                    break;
                }
                if (!left) {
                    return fail((int)SYSCALL_E2BIG);
                }
                msg.size += n;
            }
        }
        int status = udp_bind(0);
        if (status < 0) {
            return fail(status);
        }
        uint32_t peer = msg.node;
        port = msg.port;
        status = transfer(&msg, 1);
        if (status < 0) {
            return fail(status);
        }
        if (ask) {
            status = transfer(&msg, 0);
            if (status < 0 || msg.node != peer || msg.port != port) {
                return fail(status < 0 ? status : (int)SYSCALL_EIO);
            }
            status = write_all(STDOUT, msg.data, msg.size);
        }
        return status < 0 ? fail(status) : 0;
    }
    fprintf(STDERR, "usage: udp [recv|echo PORT] or udp send|ask NODE PORT [WORD]\n");
    return 1;
}
