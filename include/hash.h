#ifndef HASH_H
#define HASH_H

#include "shell.h"

char *sh_path_find(const struct sh_state *state, const char *name);

const char *sh_hash_peek(const struct sh_state *state, const char *name);

const char *sh_hash_use(const struct sh_state *state, const char *name);

int sh_hash_builtin(const struct sh_state *state, char *const argv[]);

void sh_hash_destroy(void);

#endif
