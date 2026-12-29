#ifndef PATHNAME_H
#define PATHNAME_H

#include <stdbool.h>
#include <stddef.h>

struct sh_pathnames {
    char **items;
    size_t count;
    size_t capacity;
};

bool sh_pathnames_find(const char *pattern, struct sh_pathnames *found);
void sh_pathnames_destroy(struct sh_pathnames *found);

void sh_escape_unclosed_brackets(const char *pattern, char *escaped_pattern);

#endif
