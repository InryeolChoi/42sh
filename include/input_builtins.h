#ifndef INPUT_BUILTINS_H
#define INPUT_BUILTINS_H

#include "shell.h"

int sh_read_builtin(struct sh_state *state, char *const argv[]);

int sh_getopts_builtin(struct sh_state *state, char *const argv[]);

#endif
