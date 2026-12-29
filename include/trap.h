#ifndef TRAP_H
#define TRAP_H

#include "shell.h"

struct sh_jobs_traps;

void sh_trap_set_shell(struct sh_state *state);

int sh_trap_builtin(struct sh_state *state, char *const argv[]);

/* Run the actions for the signals that have come. The status is as before. */
void sh_trap_run(struct sh_state *state);

/*
 * Run the action for the end of the shell or subshell, if there is one, and return
 * the status to end with, which is otherwise the given one.
 */
int sh_trap_finish(struct sh_state *state, int status);

/*
 * In a child, after its other signals are set up: signals with an action get their
 * default one, and what is ignored stays so.
 */
void sh_trap_enter_child(struct sh_state *state);

/* Ignore again what is to be ignored, after the signals were restored. */
void sh_trap_keep_ignored(void);

/* Is there an action, other than to ignore it? */
bool sh_trap_is_set(int signal);

/* What the job registry has to know to stop waiting. */
const struct sh_jobs_traps *sh_trap_watched(void);

void sh_trap_destroy(void);

#endif
