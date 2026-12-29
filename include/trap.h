#ifndef TRAP_H
#define TRAP_H

#include "shell.h"

struct sh_jobs_traps;

void sh_trap_set_shell(struct sh_state *state);

int sh_trap_builtin(const struct sh_state *state, char *const argv[]);

void sh_trap_run_pending(struct sh_state *state);

int sh_trap_run_exit(struct sh_state *state, int status);

void sh_trap_reset_in_child(struct sh_state *state);

void sh_trap_ignore_again(void);

bool sh_trap_is_set(int signal);

const struct sh_jobs_traps *sh_trap_signals_ending_wait(void);

void sh_trap_destroy(void);

#endif
