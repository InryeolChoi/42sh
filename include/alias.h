#ifndef ALIAS_H
#define ALIAS_H

#include <stdbool.h>
#include <stddef.h>

const char *sh_alias_find(const char *name);

const char *sh_alias_name(size_t index);

bool sh_alias_expand(const char *source, char **expanded);

int sh_alias_builtin(char *const argv[]);
int sh_unalias_builtin(char *const argv[]);

void sh_alias_destroy(void);

#endif
