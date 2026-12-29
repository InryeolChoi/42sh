#ifndef SCRIPT_H
#define SCRIPT_H

#include "shell.h"

/*
 * The whole text of a script, so that no descriptor is open while it runs. Null
 * after a diagnostic, with the exit status in *status. The caller frees it.
 */
char *sh_script_read(const char *path, int *status);

int sh_eval_builtin(struct sh_state *state, char *const argv[]);

/* The dot builtin: run a script in this shell. */
int sh_source_builtin(struct sh_state *state, char *const argv[]);

#endif
