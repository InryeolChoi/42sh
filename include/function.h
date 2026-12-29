#ifndef FUNCTION_H
#define FUNCTION_H

#include "shell.h"

/*
 * The functions of the process. Subshells and substitutions inherit them, and
 * what they change does not come back.
 */
struct sh_function {
    char *name;
    struct sh_node *body;
    char *source; /* The text that the offsets in the body refer to. */
    size_t line;  /* The number of its first line. */
    unsigned uses; /* Calls that run it, and the table. */
    struct sh_function *next;
};

const struct sh_function *sh_function_find(const char *name);

/* The names in their order; null behind the last one. */
const char *sh_function_name(size_t index);

/* Define or replace a function. It shares the body with its tree. */
bool sh_function_define(const char *name, struct sh_node *body, const char *source,
    size_t line);

/* Forget a function. False if there is none. */
bool sh_function_unset(const char *name);

/* While a call has a function, it stays valid, whatever becomes of its name. */
struct sh_function *sh_function_acquire(const char *name);
void sh_function_release(struct sh_function *function);

void sh_function_destroy(void);

#endif
