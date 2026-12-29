#ifndef KILL_H
#define KILL_H

#include "shell.h"

/* kill [-s signal | -signal] process ... and kill -l [status ...] */
int sh_kill_builtin(struct sh_state *state, char *const argv[]);

#endif
