#ifndef SCRIPT_H
#define SCRIPT_H

#include "shell.h"

char *sh_script_read(const char *path, int *status);

int sh_eval_builtin(struct sh_state *state, char *const argv[]);

int sh_source_file(struct sh_state *state, const char *path);

int sh_source_builtin(struct sh_state *state, char *const argv[]);

#endif
