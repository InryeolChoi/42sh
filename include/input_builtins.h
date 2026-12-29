#ifndef INPUT_BUILTINS_H
#define INPUT_BUILTINS_H

#include "shell.h"

/*
 * read [-r] [-d delimiter] [name ...]. The status is 1 at the end of the input,
 * where the names still get what was read, and more after an error.
 */
int sh_read_builtin(struct sh_state *state, char *const argv[]);

/* getopts options name [argument ...]. The status is 1 behind the last option. */
int sh_getopts_builtin(struct sh_state *state, char *const argv[]);

#endif
