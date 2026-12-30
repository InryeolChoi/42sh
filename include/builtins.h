#ifndef BUILTINS_H
#define BUILTINS_H

#include "shell.h"

const char *const *sh_builtin_names(void);
bool sh_is_builtin(const char *name);
bool sh_print_quoted(const char *value);

#define SH_SPECIAL_ERROR 256
#define SH_UNREAD_COMMANDS 512

int sh_run_builtin(struct sh_state *state, char *const argv[]);
bool sh_init_pwd(struct sh_state *state);
size_t sh_first_operand(char *const argv[]);

#endif
