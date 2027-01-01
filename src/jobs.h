#ifndef TINYSHELL_JOBS_H
#define TINYSHELL_JOBS_H

#include "parser.h"

#include <sys/types.h>

/* Take control of the terminal when interactive; call once at startup. */
void jobs_init(int interactive);

/* Run a pipeline as one job. Returns its exit status (0 for background). */
int launch_pipeline(const pipeline_t *p, const char *cmdline);

/* Collect finished or stopped background jobs and report them. */
void jobs_notify(void);

void jobs_print(void);

/* Continue a job in the foreground/background. spec is "%N", "N" or NULL. */
int job_resume(const char *spec, int foreground);

/* Apply redirections to the current process. Returns -1 on error. */
int apply_redirs(const command_t *c);

#endif
