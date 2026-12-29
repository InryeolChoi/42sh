#ifndef BUILTINS_H
#define BUILTINS_H

#include "shell.h"

/* All of them, with a null at the end. */
const char *const *sh_builtin_names(void);
bool sh_is_builtin(const char *name);
/* Write a value to the standard output so that the shell reads it as it is. */
bool sh_print_quoted(const char *value);

/*
 * Added to the status by a special builtin after an error that ends a shell which
 * is not interactive.
 */
#define SH_SPECIAL_ERROR 256

/* All but exec, which has to do with the redirections. */
int sh_run_builtin(struct sh_state *state, char *const argv[]);
bool sh_init_pwd(struct sh_state *state);

#endif
