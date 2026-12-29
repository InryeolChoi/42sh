#ifndef COMMAND_H
#define COMMAND_H

#include "shell.h"

size_t sh_command_name_index(char *const argv[], bool *standard);

char *sh_standard_path_find(const char *name);

int sh_command_builtin(const struct sh_state *state, char *const argv[]);

int sh_type_builtin(const struct sh_state *state, char *const argv[]);

#endif
