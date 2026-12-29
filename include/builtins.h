#ifndef BUILTINS_H
#define BUILTINS_H

#include "shell.h"

bool sh_is_builtin(const char *name);
int sh_run_builtin(struct sh_state *state, char *const argv[]);
bool sh_init_pwd(struct sh_state *state);

#endif
