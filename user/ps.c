#include "ulib.h"

int main(void) {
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
