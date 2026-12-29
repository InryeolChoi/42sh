#ifndef EXPANSION_H
#define EXPANSION_H

#include "shell.h"

struct sh_fields {
    char **items;
    size_t count;
    size_t capacity;
};

bool sh_expand_fields(struct sh_state *state, const char *raw,
    struct sh_fields *fields, int *status);
void sh_fields_destroy(struct sh_fields *fields);

char *sh_expand_string(struct sh_state *state, const char *raw);

char *sh_expand_pattern(struct sh_state *state, const char *raw);

char *sh_expand_assignment(struct sh_state *state, const char *raw,
    int *status);

bool sh_expand_declaration(struct sh_state *state, const char *raw,
    struct sh_fields *fields);

#endif
