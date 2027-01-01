/* Interactive shell: pipelines, redirection, background jobs, Ctrl-C. */
#include "ulib.h"
#include "job_commands.h"

#define LINE_MAX     256
#define KEY_INTERRUPT 0x03
#define MAX_TOKENS   64
#define MAX_STAGES   6
#define PATH_SIZE    64

struct stage {
    char *argv[EXEC_MAX_ARGS + 1];
    int argc;
    const char *input;
    const char *output;
    int append;
};

struct pipeline {
    struct stage stages[MAX_STAGES];
    int count;
    int background;
};

static char token_text[LINE_MAX * 2];
/* Set when this shell owns the terminal and may hand it to its jobs. */
static int job_control;

static void complain(const char *message) {
    fprintf(STDERR, "sh: %s\n", message);
}

/*
 * Split a line into words. Operators become their own tokens, and quoted text
 * stays one word. is_operator tells `>` from `">"`.
 */
static int tokenize(const char *line, char **tokens, char *is_operator) {
    char *out = token_text;
    int count = 0;

    while (1) {
        while (*line == ' ' || *line == '\t') {
            line++;
        }
        if (*line == '\0' || *line == '#') {
            return count;
        }
        if (count == MAX_TOKENS) {
            complain("too many words");
            return -1;
        }
        tokens[count] = out;
        is_operator[count] = 0;

        if (strchr("|<>&", *line)) {
            is_operator[count] = 1;
            *out++ = *line;
            if (line[0] == '>' && line[1] == '>') {
                *out++ = *++line;
            }
            line++;
        } else {
            while (*line && !strchr(" \t|<>&", *line)) {
                if (*line == '"' || *line == '\'') {
                    char quote = *line++;
                    while (*line && *line != quote) {
                        *out++ = *line++;
                    }
                    if (!*line) {
                        complain("missing closing quote");
                        return -1;
                    }
                    line++;
                } else {
                    *out++ = *line++;
                }
            }
        }
        *out++ = '\0';
        count++;
    }
}

static int parse(char **tokens, const char *is_operator, int count,
                 struct pipeline *pipeline) {
    struct stage *stage = &pipeline->stages[0];

    memset(pipeline, 0, sizeof(*pipeline));
    pipeline->count = 1;

    for (int i = 0; i < count; i++) {
        if (!is_operator[i]) {
            if (stage->argc == (int)EXEC_MAX_ARGS - 1) {
                complain("too many arguments");
                return 0;
            }
            stage->argv[stage->argc++] = tokens[i];
            continue;
        }
        if (tokens[i][0] == '&') {
            if (i != count - 1) {
                complain("'&' must end the line");
                return 0;
            }
            pipeline->background = 1;
            continue;
        }
        if (tokens[i][0] == '|') {
            if (stage->argc == 0) {
                complain("missing command before '|'");
                return 0;
            }
            if (pipeline->count == MAX_STAGES) {
                complain("pipeline is too long");
                return 0;
            }
            stage = &pipeline->stages[pipeline->count++];
            continue;
        }
        if (i + 1 == count || is_operator[i + 1]) {
            complain("missing file name after redirection");
            return 0;
        }
        if (tokens[i][0] == '<') {
            stage->input = tokens[++i];
        } else {
            stage->append = tokens[i][1] == '>';
            stage->output = tokens[++i];
        }
    }
    if (stage->argc == 0) {
        complain("missing command");
        return 0;
    }
    return 1;
}

static void redirect(const char *name, uint32_t flags, int target, int append) {
    char path[PATH_SIZE];
    int fd = (int)SYSCALL_EINVAL;

    if (make_path(name, path, sizeof(path))) {
        fd = open(path, flags);
    }
    if (fd >= 0 && append) {
        int end = lseek(fd, 0, SYS_SEEK_END);
        if (end < 0) {
            fd = end;
        }
    }
    if (fd < 0) {
        report("sh", name, fd);
        exit(1);
    }
    (void)dup2(fd, target);
    if (fd != target) {
        (void)close(fd);
    }
}

static int run_builtin(const struct stage *stage);

static __attribute__((noreturn)) void run_stage(const struct stage *stage) {
    char path[PATH_SIZE];
    int error = (int)SYSCALL_ENOENT;

    if (stage->input) {
        redirect(stage->input, O_RDONLY, STDIN, 0);
    }
    if (stage->output) {
        redirect(stage->output,
                 O_WRONLY | O_CREAT | (stage->append ? 0 : O_TRUNC), STDOUT,
                 stage->append);
    }
    if (run_builtin(stage)) {
        exit(0);
    }
    if (make_path(stage->argv[0], path, sizeof(path))) {
        error = exec(path, stage->argv);
    }
    if ((uint32_t)error == SYSCALL_ENOENT) {
        fprintf(STDERR, "Unknown command: %s\nType 'help' for available commands.\n",
                stage->argv[0]);
    } else {
        report("sh", stage->argv[0], error);
    }
    exit(127);
}

static void describe_end(const char *name, uint32_t status) {
    if (WIFSIGNALED(status) && WTERMSIG(status) != SIGINT) {
        const char *reason = "killed";

        switch (WTERMSIG(status)) {
            case SIGSEGV: reason = "memory access violation"; break;
            case SIGFPE:  reason = "arithmetic or FPU fault"; break;
            case SIGILL:  reason = "illegal instruction"; break;
            case SIGTRAP: reason = "breakpoint trap"; break;
            case SIGTERM: reason = "terminated"; break;
            default: break;
        }
        printf("%s: %s (signal %u)\n", name, reason, WTERMSIG(status));
    }
}

/*
 * The first process of a foreground job waits at the gate until the job owns
 * the terminal, because reading from it earlier fails. The gate is a pipe that
 * nobody writes to: closing it lets the reader through.
 */
static void wait_at_gate(int gate[2]) {
    char unused;

    (void)close(gate[1]);
    (void)read(gate[0], &unused, 1);
    (void)close(gate[0]);
}

static void close_gate(int gate[2]) {
    if (gate[0] >= 0) {
        (void)close(gate[0]);
        (void)close(gate[1]);
        gate[0] = -1;
        gate[1] = -1;
    }
}

static void run_pipeline(const struct pipeline *pipeline) {
    int pids[MAX_STAGES];
    int gate[2] = {-1, -1};
    int started = 0;
    int group = 0;
    int previous_read = -1;
    int takes_terminal = job_control && !pipeline->background;
    /* Without job control Ctrl-C has to reach the shell and its job alike. */
    int own_group = job_control || pipeline->background;

    if (takes_terminal && pipe(gate) < 0) {
        /* Start without a gate, or `kill` could not end what holds the pipes. */
        gate[0] = -1;
        gate[1] = -1;
    }

    for (int i = 0; i < pipeline->count; i++) {
        int fds[2] = {-1, -1};
        int last = i == pipeline->count - 1;
        int pid;

        if (!last) {
            int error = pipe(fds);
            if (error < 0) {
                report("sh", "pipe", error);
                break;
            }
        }
        pid = fork();
        if (pid == 0) {
            /* Parent and child both set the group, so neither can be late. */
            if (own_group) {
                (void)setpgid(0, group);
            }
            if (gate[0] >= 0) {
                wait_at_gate(gate);
            }
            if (previous_read >= 0) {
                (void)dup2(previous_read, STDIN);
                (void)close(previous_read);
            }
            if (!last) {
                (void)dup2(fds[1], STDOUT);
                (void)close(fds[0]);
                (void)close(fds[1]);
            }
            run_stage(&pipeline->stages[i]);
        }
        if (previous_read >= 0) {
            (void)close(previous_read);
        }
        previous_read = fds[0];
        if (!last) {
            (void)close(fds[1]);
        }
        if (pid < 0) {
            report("sh", "fork", pid);
            break;
        }
        if (group == 0) {
            group = pid;
        }
        if (own_group) {
            (void)setpgid(pid, group);
        }
        if (started == 0 && takes_terminal) {
            (void)tcsetpgrp(group);
            close_gate(gate);
        }
        pids[started++] = pid;
    }
    if (previous_read >= 0) {
        (void)close(previous_read);
    }
    close_gate(gate);

    if (started < pipeline->count) {
        /* Half a pipeline is useless and might never end by itself. */
        for (int i = 0; i < started; i++) {
            (void)kill(pids[i], SIGKILL);
        }
    } else if (pipeline->background) {
        printf("[%d]\n", pids[started - 1]);
        return;
    }
    for (int i = 0; i < started; i++) {
        uint32_t status = 0;
        if (waitpid(pids[i], &status, 0) == pids[i] &&
            started == pipeline->count) {
            describe_end(pipeline->stages[i].argv[0], status);
        }
    }
    if (takes_terminal) {
        (void)tcsetpgrp(0);
    }
}

static void reap_background(void) {
    uint32_t status = 0;
    int pid;

    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
        printf("[%d] done\n", pid);
    }
}

static void print_help(void) {
    printf("Available commands:\n"
           "  ls [-l] cat echo wc rm cp hexdump chmod  files\n"
           "  ps kill sleep id runas                   processes\n"
           "  free uptime version paint                system\n"
           "  clear sync reboot poweroff exit\n"
           "Also: a | b   a < in   a > out   a >> out   a &   Ctrl-C   Ctrl-D\n"
           "Tests: usertests, crash, leaks\n");
}

/* Commands without a program file. Returns 0 if it is not one. */
static int run_builtin(const struct stage *stage) {
    const char *name = stage->argv[0];

    if (strcmp(name, "help") == 0) {
        print_help();
    } else if (strcmp(name, "version") == 0) {
        printf("x86 Bare Metal OS v1.0.0\n");
    } else if (strcmp(name, "clear") == 0) {
        clear_screen();
    } else if (strcmp(name, "exit") == 0) {
        exit(0);
    } else if (strcmp(name, "sync") == 0) {
        int error = sync();
        if (error < 0) {
            report("sh", "sync", error);
        }
    } else if (strcmp(name, "reboot") == 0) {
        report("sh", "reboot", reboot(SYS_REBOOT_RESTART));
    } else if (strcmp(name, "poweroff") == 0) {
        report("sh", "poweroff", reboot(SYS_REBOOT_POWEROFF));
    } else {
        return 0;
    }
    return 1;
}

static void run_line(const char *line) {
    static struct pipeline pipeline;
    char *tokens[MAX_TOKENS];
    char is_operator[MAX_TOKENS];
    int count = tokenize(line, tokens, is_operator);

    if (count <= 0 || !parse(tokens, is_operator, count, &pipeline)) {
        return;
    }
    if (pipeline.count == 1 && !pipeline.background &&
        !pipeline.stages[0].output && !pipeline.stages[0].input) {
        /* Keep recovery available even if fork cannot allocate a slot.
         * Pipelines, redirections and background jobs still exec the tools. */
        const struct stage *stage = &pipeline.stages[0];
        if (strcmp(stage->argv[0], "ps") == 0) {
            (void)command_ps();
            return;
        }
        if (strcmp(stage->argv[0], "kill") == 0) {
            (void)command_kill(stage->argc, stage->argv);
            return;
        }
        if (run_builtin(stage)) {
            return;
        }
    }
    run_pipeline(&pipeline);
}

/*
 * Returns 1 with a line, 0 at the end of the input, or a negative error. Takes
 * one byte at a time, because what follows the line may be meant for the
 * command on it.
 */
static int read_line(char *line) {
    int length = 0;
    int count;
    char c;

    while ((count = read(STDIN, &c, 1)) > 0 && c != '\n') {
        if (c == KEY_INTERRUPT) {
            length = 0;
        } else if (length < LINE_MAX) {
            line[length++] = c;
        }
    }
    if (count < 0 || (count == 0 && length == 0)) {
        return count;
    }
    if (length == LINE_MAX) {
        complain("line is too long");
        length = 0;
    }
    line[length] = '\0';
    return 1;
}

int main(void) {
    char line[LINE_MAX];

    job_control = tcsetpgrp(0) == 0;
    printf("Shell ready. Type 'help' for commands.\n");

    while (1) {
        int result;

        reap_background();
        printf("> ");
        result = read_line(line);
        if (result < 0) {
            report("sh", "input", result);
            return 1;
        }
        if (result == 0) {
            printf("\n");
            return 0;
        }
        /* A child may have exited while the prompt was waiting. Reclaim
         * its slot before the next command needs to fork. */
        reap_background();
        run_line(line);
    }
}
