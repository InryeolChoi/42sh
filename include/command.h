#ifndef COMMAND_H
#define COMMAND_H

#include "shell.h"

/*
 * The index in argv, which begins with "command", of the command to run. *standard
 * is set if that is to be searched where the standard utilities are. 0 if there is
 * nothing to run: the builtin does the rest.
 */
size_t sh_command_prefix(char *const argv[], bool *standard);

/* The path of a standard utility, or null. The caller frees it. */
char *sh_standard_path_find(const char *name);

/* command without a command to run: -v, -V and wrong options. */
int sh_command_builtin(const struct sh_state *state, char *const argv[]);

int sh_type_builtin(const struct sh_state *state, char *const argv[]);

#endif
