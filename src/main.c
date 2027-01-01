#define _POSIX_C_SOURCE 200809L
#include "builtins.h"
#include "jobs.h"
#include "parser.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Run a builtin in the shell itself, with its redirections undone afterwards. */
static int run_builtin_here(const command_t *c, int last_status) {
    int saved[3];
    fflush(stdout);
    for (int fd = 0; fd < 3; fd++) saved[fd] = fcntl(fd, F_DUPFD_CLOEXEC, 10);

    int status = apply_redirs(c) < 0 ? 1 : run_builtin(c, last_status);

    fflush(stdout);
    for (int fd = 0; fd < 3; fd++) {
        if (saved[fd] < 0) continue;
        dup2(saved[fd], fd);
        close(saved[fd]);
    }
    return status;
}

static int run_line(char *line, int last_status) {
    pipeline_t p;
    line[strcspn(line, "\n")] = '\0';

    int parsed = parse_line(line, last_status, &p);
    if (parsed == 0) return last_status;
    if (parsed < 0) return 2;

    int status;
    if (p.ncmds == 1 && !p.background && is_builtin(p.cmds[0].argv[0]))
        status = run_builtin_here(&p.cmds[0], last_status);
    else
        status = launch_pipeline(&p, line + strspn(line, " \t"));
    pipeline_free(&p);
    return status;
}

int main(int argc, char **argv) {
    FILE *input = stdin;
    if (argc == 3 && strcmp(argv[1], "-c") == 0) {
        if (!*argv[2]) return 0;
        input = fmemopen(argv[2], strlen(argv[2]), "r");
        if (!input) {
            perror("tinyshell");
            return 1;
        }
    } else if (argc != 1) {
        fprintf(stderr, "usage: tinyshell [-c commands]\n");
        return 2;
    } else {
        /* never read ahead: the rest of stdin belongs to the commands we run */
        setvbuf(stdin, NULL, _IONBF, 0);
    }

    int interactive = input == stdin && isatty(STDIN_FILENO);
    jobs_init(interactive);

    char *line = NULL;
    size_t cap = 0;
    int status = 0;
    for (;;) {
        jobs_notify();
        if (interactive) printf("TinyShell> ");
        fflush(stdout);
        if (getline(&line, &cap, input) < 0) break;
        status = run_line(line, status);
    }
    if (interactive) printf("\n");

    free(line);
    if (input != stdin) fclose(input);
    return status;
}
