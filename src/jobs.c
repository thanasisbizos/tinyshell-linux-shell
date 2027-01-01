#define _POSIX_C_SOURCE 200809L
#include "jobs.h"

#include "builtins.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

typedef enum { PROC_RUNNING, PROC_STOPPED, PROC_DONE } proc_state_t;

typedef struct {
    pid_t pid;
    proc_state_t state;
    int status;             /* raw status from waitpid() */
} proc_t;

typedef struct job {
    struct job *next;
    int id;
    pid_t pgid;
    proc_t *procs;
    size_t nprocs;
    char *cmdline;
    int notified;           /* the user already knows that it is stopped */
    int has_tmodes;
    struct termios tmodes;  /* terminal settings to restore on fg */
} job_t;

static job_t *job_list;     /* ordered by id */
static int job_control;
static pid_t shell_pgid;
static struct termios shell_tmodes;

static const int tty_signals[] = { SIGINT, SIGQUIT, SIGTSTP, SIGTTIN, SIGTTOU };

static void set_tty_signals(void (*handler)(int)) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handler;
    sigemptyset(&sa.sa_mask);
    for (size_t i = 0; i < sizeof(tty_signals) / sizeof(*tty_signals); i++)
        sigaction(tty_signals[i], &sa, NULL);
}

void jobs_init(int interactive) {
    job_control = interactive;
    if (!job_control) return;

    /* if we were started in the background, wait until we are foregrounded */
    while (tcgetpgrp(STDIN_FILENO) != (shell_pgid = getpgrp()))
        kill(-shell_pgid, SIGTTIN);

    set_tty_signals(SIG_IGN);

    shell_pgid = getpid();
    /* a session leader already has its own group, and setpgid() refuses it */
    if (getpgrp() != shell_pgid && setpgid(0, shell_pgid) < 0) {
        perror("tinyshell: setpgid");
        exit(1);
    }
    tcsetpgrp(STDIN_FILENO, shell_pgid);
    tcgetattr(STDIN_FILENO, &shell_tmodes);
}

/* ---- job list ---- */

static job_t *job_add(const char *cmdline, size_t max_procs) {
    job_t **tail = &job_list;
    int id = 1;
    while (*tail) {
        id = (*tail)->id + 1;
        tail = &(*tail)->next;
    }
    job_t *j = xrealloc(NULL, sizeof(*j));
    memset(j, 0, sizeof(*j));
    j->id = id;
    j->cmdline = xstrdup(cmdline);
    j->procs = xrealloc(NULL, max_procs * sizeof(*j->procs));
    *tail = j;
    return j;
}

static void job_remove(job_t *job) {
    for (job_t **p = &job_list; *p; p = &(*p)->next) {
        if (*p == job) {
            *p = job->next;
            free(job->cmdline);
            free(job->procs);
            free(job);
            return;
        }
    }
}

static int job_done(const job_t *j) {
    for (size_t i = 0; i < j->nprocs; i++)
        if (j->procs[i].state != PROC_DONE) return 0;
    return 1;
}

/* Nothing in the job is running: every process is stopped or finished. */
static int job_idle(const job_t *j) {
    for (size_t i = 0; i < j->nprocs; i++)
        if (j->procs[i].state == PROC_RUNNING) return 0;
    return 1;
}

static int job_status(const job_t *j) {
    int st = j->procs[j->nprocs - 1].status;
    if (WIFSTOPPED(st)) return 128 + WSTOPSIG(st);
    if (WIFSIGNALED(st)) return 128 + WTERMSIG(st);
    return WEXITSTATUS(st);
}

static void update_process(pid_t pid, int status) {
    for (job_t *j = job_list; j; j = j->next) {
        for (size_t i = 0; i < j->nprocs; i++) {
            if (j->procs[i].pid != pid) continue;
            if (WIFCONTINUED(status)) {
                j->procs[i].state = PROC_RUNNING;
                j->notified = 0;
                return;
            }
            j->procs[i].status = status;
            j->procs[i].state = WIFSTOPPED(status) ? PROC_STOPPED : PROC_DONE;
            return;
        }
    }
}

/*
 * Children are only ever reaped here and in wait_foreground(), from normal
 * code. There is no SIGCHLD handler, so the job list needs no locking.
 */
static void poll_children(void) {
    int status;
    pid_t pid;
    while ((pid = waitpid(-1, &status, WNOHANG | WUNTRACED | WCONTINUED)) > 0)
        update_process(pid, status);
}

void jobs_notify(void) {
    poll_children();
    for (job_t *j = job_list, *next; j; j = next) {
        next = j->next;
        if (job_done(j)) {
            if (job_control) {
                int st = j->procs[j->nprocs - 1].status;
                if (WIFSIGNALED(st))
                    printf("[%d]+ %s  %s\n", j->id, strsignal(WTERMSIG(st)), j->cmdline);
                else if (WEXITSTATUS(st) != 0)
                    printf("[%d]+ Exit %d  %s\n", j->id, WEXITSTATUS(st), j->cmdline);
                else
                    printf("[%d]+ Done  %s\n", j->id, j->cmdline);
            }
            job_remove(j);
        } else if (job_idle(j) && !j->notified) {
            if (job_control) printf("[%d]+ Stopped  %s\n", j->id, j->cmdline);
            j->notified = 1;
        }
    }
}

void jobs_print(void) {
    poll_children();
    for (job_t *j = job_list; j; j = j->next) {
        const char *state = job_done(j) ? "Done" : job_idle(j) ? "Stopped" : "Running";
        printf("[%d] %d %s  %s\n", j->id, (int)j->pgid, state, j->cmdline);
    }
}

/* ---- foreground and background ---- */

static int wait_foreground(job_t *j) {
    while (!job_idle(j)) {
        int status;
        pid_t pid = waitpid(-1, &status, WUNTRACED);
        if (pid > 0) {
            update_process(pid, status);
        } else if (errno != EINTR) {
            perror("tinyshell: waitpid");
            job_remove(j);
            return 1;
        }
    }

    if (job_control) {
        tcsetpgrp(STDIN_FILENO, shell_pgid);
        if (!job_done(j)) {
            j->has_tmodes = tcgetattr(STDIN_FILENO, &j->tmodes) == 0;
            tcsetattr(STDIN_FILENO, TCSADRAIN, &shell_tmodes);
        } else if (WIFSIGNALED(j->procs[j->nprocs - 1].status)) {
            /* a killed program could not clean up the terminal itself */
            tcsetattr(STDIN_FILENO, TCSADRAIN, &shell_tmodes);
        } else {
            /* keep deliberate changes, such as those made by stty */
            tcgetattr(STDIN_FILENO, &shell_tmodes);
        }
    }

    int result = job_status(j);
    if (job_done(j)) {
        int st = j->procs[j->nprocs - 1].status;
        if (job_control && WIFSIGNALED(st)) {
            if (WTERMSIG(st) == SIGINT) printf("\n");
            else if (WTERMSIG(st) != SIGPIPE) printf("%s\n", strsignal(WTERMSIG(st)));
        }
        job_remove(j);
    } else {
        printf("\n[%d]+ Stopped  %s\n", j->id, j->cmdline);
        j->notified = 1;
    }
    return result;
}

static job_t *find_job(const char *spec) {
    job_t *last = NULL;
    long id = 0;
    if (spec) {
        char *end;
        if (*spec == '%') spec++;
        id = strtol(spec, &end, 10);
        if (end == spec || *end || id <= 0) return NULL;
    }
    for (job_t *j = job_list; j; j = j->next) {
        if (job_done(j)) continue;
        if (spec && j->id == id) return j;
        last = j;
    }
    return spec ? NULL : last;
}

int job_resume(const char *spec, int foreground) {
    const char *name = foreground ? "fg" : "bg";
    if (!job_control) {
        fprintf(stderr, "%s: no job control\n", name);
        return 1;
    }
    poll_children();
    job_t *j = find_job(spec);
    if (!j) {
        fprintf(stderr, "%s: no such job%s%s\n", name, spec ? ": " : "", spec ? spec : "");
        return 1;
    }

    for (size_t i = 0; i < j->nprocs; i++)
        if (j->procs[i].state == PROC_STOPPED) j->procs[i].state = PROC_RUNNING;
    j->notified = 0;

    if (foreground) {
        printf("%s\n", j->cmdline);
        fflush(stdout);
        tcsetpgrp(STDIN_FILENO, j->pgid);
        if (j->has_tmodes) tcsetattr(STDIN_FILENO, TCSADRAIN, &j->tmodes);
    } else {
        printf("[%d]+ %s &\n", j->id, j->cmdline);
    }
    if (kill(-j->pgid, SIGCONT) < 0) perror("tinyshell: kill");
    return foreground ? wait_foreground(j) : 0;
}

/* ---- launching ---- */

int apply_redirs(const command_t *c) {
    for (size_t i = 0; i < c->nredirs; i++) {
        const redir_t *r = &c->redirs[i];
        int flags = O_RDONLY, target = STDIN_FILENO;
        if (r->type != REDIR_IN) {
            flags = O_WRONLY | O_CREAT | (r->type == REDIR_APPEND ? O_APPEND : O_TRUNC);
            target = r->type == REDIR_ERR ? STDERR_FILENO : STDOUT_FILENO;
        }
        int fd = open(r->path, flags, 0666);
        if (fd < 0) {
            fprintf(stderr, "tinyshell: %s: %s\n", r->path, strerror(errno));
            return -1;
        }
        if (fd != target) {
            dup2(fd, target);
            close(fd);
        }
    }
    return 0;
}

static void run_child(const command_t *c, pid_t pgid, int background, int in, int out) {
    if (job_control) {
        setpgid(0, pgid);
        /* SIGTTOU is still ignored here, otherwise tcsetpgrp() would stop us */
        if (!background) tcsetpgrp(STDIN_FILENO, pgid ? pgid : getpid());
        set_tty_signals(SIG_DFL);
        job_control = 0;    /* "fg | cat" must not touch the terminal */
    } else if (background && in == STDIN_FILENO) {
        /* without job control a background job must not eat our input */
        int null = open("/dev/null", O_RDONLY);
        if (null >= 0) in = null;
    }

    if (in != STDIN_FILENO) {
        dup2(in, STDIN_FILENO);
        close(in);
    }
    if (out != STDOUT_FILENO) {
        dup2(out, STDOUT_FILENO);
        close(out);
    }
    if (apply_redirs(c) < 0) _exit(1);

    if (is_builtin(c->argv[0])) {
        int status = run_builtin(c, 0);
        fflush(stdout);
        _exit(status);
    }

    execvp(c->argv[0], c->argv);
    if (errno == ENOENT && !strchr(c->argv[0], '/')) {
        fprintf(stderr, "tinyshell: %s: command not found\n", c->argv[0]);
        _exit(127);
    }
    int code = errno == ENOENT ? 127 : 126;
    fprintf(stderr, "tinyshell: %s: %s\n", c->argv[0], strerror(errno));
    _exit(code);
}

int launch_pipeline(const pipeline_t *p, const char *cmdline) {
    job_t *j = job_add(cmdline, p->ncmds);
    int in = STDIN_FILENO;

    fflush(stdout);
    for (size_t i = 0; i < p->ncmds; i++) {
        int fds[2] = { -1, -1 };
        int out = STDOUT_FILENO;
        if (i + 1 < p->ncmds) {
            if (pipe(fds) < 0) {
                perror("tinyshell: pipe");
                break;
            }
            out = fds[1];
        }

        pid_t pid = fork();
        if (pid == 0) {
            if (fds[0] >= 0) close(fds[0]);
            run_child(&p->cmds[i], j->pgid, p->background, in, out);
        }

        if (in != STDIN_FILENO) close(in);
        if (fds[1] >= 0) close(fds[1]);
        in = fds[0] >= 0 ? fds[0] : STDIN_FILENO;

        if (pid < 0) {
            perror("tinyshell: fork");
            break;
        }
        if (!j->pgid) j->pgid = pid;
        /* done in both parent and child, so that it does not matter who runs first */
        if (job_control) setpgid(pid, j->pgid);
        j->procs[j->nprocs++] = (proc_t){ .pid = pid, .state = PROC_RUNNING };
    }
    if (in != STDIN_FILENO) close(in);

    int failed = j->nprocs < p->ncmds;
    if (j->nprocs == 0) {
        job_remove(j);
        return 1;
    }
    if (p->background) {
        if (job_control) printf("[%d] %d\n", j->id, (int)j->procs[j->nprocs - 1].pid);
        return failed;
    }
    if (job_control) tcsetpgrp(STDIN_FILENO, j->pgid);
    int status = wait_foreground(j);
    return failed ? 1 : status;
}
