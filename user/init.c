/* The first process: keeps a shell running and collects orphans' exits. */
#include "ulib.h"

#define RESTART_DELAY_MS 1000u

int main(void) {
    while (1) {
        char *argv[] = {"sh", NULL};
        int shell = fork();

        if (shell == 0) {
            int error;
            (void)setpgid(0, 0);
            error = exec("/sh", argv);
            report("init", "/sh", error);
            exit(127);
        }
        if (shell < 0) {
            report("init", "fork", shell);
            (void)sleep_ms(RESTART_DELAY_MS);
            continue;
        }

        while (1) {
            uint32_t status = 0;
            int pid = waitpid(-1, &status, 0);
            if (pid == shell) {
                /* Slow down in case the shell cannot start at all. */
                if (status != 0) {
                    printf("init: shell ended abnormally, restarting it\n");
                    (void)sleep_ms(RESTART_DELAY_MS);
                }
                break;
            }
            if (pid < 0) {
                break;
            }
        }
    }
}
