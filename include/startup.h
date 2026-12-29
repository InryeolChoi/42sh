#ifndef STARTUP_H
#define STARTUP_H

#include "shell.h"

/*
 * Set the variables that every shell begins with where the environment has none, and
 * always IFS, which must not come from there. False if out of memory.
 */
bool sh_startup_variables(struct sh_state *state);

/* Run the file that ENV names, if there is one, in an interactive shell. */
void sh_startup_file(struct sh_state *state);

#endif
