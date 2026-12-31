/* Exercise the real pipe implementation without a scheduler or guest. */
#include "pipe.h"
#include "process.h"
#include "syscall.h"
#include <assert.h>
#include <stdio.h>

void process_wake_pipe_waiter(int pipe_index, enum block_reason reason) {
    assert(pipe_index >= 0 && pipe_index < MAX_PIPES);
    assert(reason == BLOCK_PIPE_READ || reason == BLOCK_PIPE_WRITE);
}

static void check_capacity(int reader, int writer) {
    unsigned char byte;

    for (unsigned int used = 0; used <= PIPE_CAPACITY; used++) {
        assert(pipe_poll(reader, POLLIN | POLLOUT) == (used ? POLLIN : 0));
        assert(pipe_poll(writer, POLLIN | POLLOUT) ==
               (used < PIPE_CAPACITY ? POLLOUT : 0));
        assert(pipe_poll(reader, POLLOUT) == 0);
        assert(pipe_poll(writer, POLLIN) == 0);
        byte = (unsigned char)used;
        int written = pipe_write(writer, &byte, 1);
        assert(written == (used < PIPE_CAPACITY ? 1 : PIPE_WOULD_BLOCK));
    }
    for (unsigned int i = 0; i < PIPE_CAPACITY; i++) {
        assert(pipe_poll(reader, POLLIN) == POLLIN);
        assert(pipe_read(reader, &byte, 1) == 1);
        assert(byte == (unsigned char)i);
        assert(pipe_poll(writer, POLLOUT) == POLLOUT);
    }
    assert(pipe_poll(reader, POLLIN) == 0);
    assert(pipe_read(reader, &byte, 1) == PIPE_WOULD_BLOCK);
}

int main(void) {
    int reader, writer;
    char byte;

    pipe_init();
    assert(pipe_poll(-1, POLLIN) == POLLNVAL);
    assert(pipe_create(&reader, &writer) == PIPE_SUCCESS);
    check_capacity(reader, writer);

    assert(pipe_retain(writer) == PIPE_SUCCESS);
    assert(pipe_close(writer) == PIPE_SUCCESS);
    assert(pipe_poll(reader, POLLIN) == 0);
    assert(pipe_write(writer, "z", 1) == 1);
    assert(pipe_close(writer) == PIPE_SUCCESS);
    assert(pipe_poll(reader, 0) == POLLHUP);
    assert(pipe_poll(reader, POLLIN) == (POLLHUP | POLLIN));
    assert(pipe_read(reader, &byte, 1) == 1 && byte == 'z');
    assert(pipe_poll(reader, POLLIN) == POLLHUP);
    assert(pipe_read(reader, &byte, 1) == 0);
    assert(pipe_close(reader) == PIPE_SUCCESS);
    assert(pipe_poll(reader, POLLIN) == POLLNVAL);

    assert(pipe_create(&reader, &writer) == PIPE_SUCCESS);
    assert(pipe_retain(reader) == PIPE_SUCCESS);
    assert(pipe_close(reader) == PIPE_SUCCESS);
    assert(pipe_poll(writer, POLLOUT) == POLLOUT);
    assert(pipe_close(reader) == PIPE_SUCCESS);
    assert(pipe_poll(writer, 0) == POLLERR);
    assert(pipe_poll(writer, POLLOUT) == POLLERR);
    assert(pipe_write(writer, "x", 1) == PIPE_BROKEN);
    assert(pipe_close(writer) == PIPE_SUCCESS);
    puts("[PASS] pipe readiness at every occupancy and on final close");
    return 0;
}
