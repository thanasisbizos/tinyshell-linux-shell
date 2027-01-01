#ifndef TINYSHELL_BUILTINS_H
#define TINYSHELL_BUILTINS_H

#include "parser.h"

int is_builtin(const char *name);

/*
 * Run a builtin in the current process. last_status is what a bare "exit"
 * returns. Redirections are the caller's job.
 */
int run_builtin(const command_t *c, int last_status);

#endif
