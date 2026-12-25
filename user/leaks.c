/*
 * Shows what the shell passed on and what is left. Programs inherit every
 * descriptor the shell has open, so more than three means the shell leaked.
 */
#include "ulib.h"

int main(void) {
    int descriptors = 0;
    int pipes = 0;
    int fds[2];

    for (int fd = 0; fd < 16; fd++) {
        descriptors += dup2(fd, fd) == fd;
    }
    /* Never closed: exit does that. Six pipes fit in one process. */
    while (pipe(fds) == 0) {
        pipes++;
    }
    printf("%d descriptors, %d pipes\n", descriptors, pipes);
    return 0;
}
