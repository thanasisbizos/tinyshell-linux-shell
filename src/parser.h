#ifndef TINYSHELL_PARSER_H
#define TINYSHELL_PARSER_H

#include <stddef.h>

typedef enum { REDIR_IN, REDIR_OUT, REDIR_APPEND, REDIR_ERR } redir_type_t;

typedef struct {
    redir_type_t type;
    char *path;
} redir_t;

typedef struct {
    char **argv;        /* NULL-terminated */
    size_t argc;
    redir_t *redirs;    /* applied left to right */
    size_t nredirs;
} command_t;

typedef struct {
    command_t *cmds;    /* cmds[0] | cmds[1] | ... */
    size_t ncmds;
    int background;
} pipeline_t;

/*
 * Parse one line. last_status replaces an unquoted or double-quoted "$?".
 * Returns 1 if there is something to run, 0 for an empty line and -1 on a
 * syntax error (a message has been printed). *out needs pipeline_free() only
 * when the result is 1.
 */
int parse_line(const char *line, int last_status, pipeline_t *out);
void pipeline_free(pipeline_t *p);

/* malloc helpers that exit on failure */
void *xrealloc(void *ptr, size_t size);
char *xstrdup(const char *s);

#endif
