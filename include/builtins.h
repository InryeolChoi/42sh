#ifndef BUILTINS_H
#define BUILTINS_H

#include "shell.h"

/* All of them, with a null at the end. */
const char *const *sh_builtin_names(void);
bool sh_is_builtin(const char *name);
/*
 * Added to the status by a special builtin after an error that ends a shell which
 * is not interactive.
 */
#define SH_SPECIAL_ERROR 256

/* All but exec, which has to do with the redirections. */
int sh_run_builtin(struct sh_state *state, char *const argv[]);

#endif
