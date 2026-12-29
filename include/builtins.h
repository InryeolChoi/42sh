#ifndef BUILTINS_H
#define BUILTINS_H

#include "shell.h"

/* All of them, with a null at the end. */
const char *const *sh_builtin_names(void);
bool sh_is_builtin(const char *name);
int sh_run_builtin(struct sh_state *state, char *const argv[]);
bool sh_init_pwd(struct sh_state *state);

#endif
