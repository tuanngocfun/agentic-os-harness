#ifndef JOB_COMMANDS_H
#define JOB_COMMANDS_H

#include "ulib.h"

/* Shared by the shell and /kill and /ps, without linking into other tools. */
static inline int command_kill(int argc, char *const argv[]) {
    int signal = SIGTERM;
    int first = 1;
    int failed = 0;

    if (argc > 1 && strcmp(argv[1], "-9") == 0) {
        signal = SIGKILL;
        first = 2;
    }
    if (first >= argc) {
        fprintf(STDERR, "usage: kill [-9] PID...\n");
        return 1;
    }
    for (int i = first; i < argc; i++) {
        uint32_t pid;
        int error = parse_uint(argv[i], &pid) ? kill((int)pid, signal) :
                                                (int)SYSCALL_EINVAL;
        if (error < 0) {
            report("kill", argv[i], error);
            failed = 1;
        }
    }
    return failed;
}

static inline int command_ps(void) {
    static const char *const states[] = {"dead", "ready", "running", "blocked",
                                         "zombie"};
    struct sys_procinfo info;

    printf("  PID  PPID  PGID STATE    HEAP  RUNS NAME\n");
    for (uint32_t i = 0; procinfo(i, &info) == 0; i++) {
        if (info.pid == 0) {
            continue;
        }
        printf("%5u %5u %5u %-8s %4u %5u %s\n", info.pid, info.parent_pid,
               info.pgid, info.state < 5 ? states[info.state] : "?",
               info.heap_bytes, info.run_count, info.name);
    }
    return 0;
}

#endif
