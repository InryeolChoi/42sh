#ifndef TRAP_H
#define TRAP_H

#include "shell.h"

struct sh_jobs_traps;

void sh_trap_set_shell(struct sh_state *state);

int sh_trap_builtin(struct sh_state *state, char *const argv[]);

void sh_trap_run(struct sh_state *state);

int sh_trap_finish(struct sh_state *state, int status);

void sh_trap_enter_child(struct sh_state *state);

void sh_trap_keep_ignored(void);

bool sh_trap_is_set(int signal);

const struct sh_jobs_traps *sh_trap_watched(void);

void sh_trap_destroy(void);

#endif
