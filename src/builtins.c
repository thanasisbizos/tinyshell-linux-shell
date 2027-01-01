#define _POSIX_C_SOURCE 200809L
#include "builtins.h"

#include "jobs.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

static int builtin_cd(const command_t *c) {
    char old[PATH_MAX], now[PATH_MAX];
    const char *dir = c->argc > 1 ? c->argv[1] : getenv("HOME");
    int back = c->argc > 1 && strcmp(dir, "-") == 0;

    if (c->argc > 2) {
        fprintf(stderr, "cd: too many arguments\n");
        return 1;
    }
    if (back) dir = getenv("OLDPWD");
    if (!dir) {
        fprintf(stderr, "cd: %s not set\n", back ? "OLDPWD" : "HOME");
        return 1;
    }
    int have_old = getcwd(old, sizeof(old)) != NULL;
    if (chdir(dir) < 0) {
        fprintf(stderr, "cd: %s: %s\n", dir, strerror(errno));
        return 1;
    }
    if (back) printf("%s\n", dir);
    if (have_old) setenv("OLDPWD", old, 1);
    if (getcwd(now, sizeof(now))) setenv("PWD", now, 1);
    return 0;
}

static int builtin_exit(const command_t *c, int last_status) {
    long code = last_status;
    if (c->argc > 1) {
        char *end;
        code = strtol(c->argv[1], &end, 10);
        if (end == c->argv[1] || *end) {
            fprintf(stderr, "exit: %s: numeric argument required\n", c->argv[1]);
            code = 2;
        }
    }
    fflush(stdout);
    /* _exit: a forked child must not run the shell's own cleanup */
    _exit((int)(code & 0xff));
}

static int builtin_help(void) {
    puts("TinyShell builtins:\n"
         "  cd [dir]      change directory (default $HOME, '-' for the previous one)\n"
         "  exit [n]      leave the shell with status n\n"
         "  jobs          list background and stopped jobs\n"
         "  fg [%N]       continue a job in the foreground\n"
         "  bg [%N]       continue a stopped job in the background\n"
         "  help          show this text\n"
         "Syntax: a | b   < in   > out   >> out   2> err   &   'quotes'   \"quotes\"   $?");
    return 0;
}

int is_builtin(const char *name) {
    static const char *const names[] = { "cd", "exit", "jobs", "fg", "bg", "help" };
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++)
        if (strcmp(name, names[i]) == 0) return 1;
    return 0;
}

int run_builtin(const command_t *c, int last_status) {
    const char *name = c->argv[0];
    if (strcmp(name, "cd") == 0) return builtin_cd(c);
    if (strcmp(name, "exit") == 0) return builtin_exit(c, last_status);
    if (strcmp(name, "fg") == 0) return job_resume(c->argv[1], 1);
    if (strcmp(name, "bg") == 0) return job_resume(c->argv[1], 0);
    if (strcmp(name, "help") == 0) return builtin_help();
    jobs_print();
    return 0;
}
