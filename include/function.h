#ifndef FUNCTION_H
#define FUNCTION_H

#include "shell.h"

struct sh_function {
    char *name;
    struct sh_node *body;
    char *source;
    size_t line;
    unsigned uses;
    struct sh_function *next;
};

const struct sh_function *sh_function_find(const char *name);

const char *sh_function_name(size_t index);

bool sh_function_define(const char *name, struct sh_node *body, const char *source,
    size_t line);

bool sh_function_unset(const char *name);

struct sh_function *sh_function_acquire(const char *name);
void sh_function_release(struct sh_function *function);

void sh_function_destroy(void);

#endif
