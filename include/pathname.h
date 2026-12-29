#ifndef PATHNAME_H
#define PATHNAME_H

#include <stdbool.h>
#include <stddef.h>

struct sh_pathnames {
    char **items;
    size_t count;
    size_t capacity;
};

/*
 * Find the files for a pattern, sorted. A backslash in it makes the next byte literal.
 * Unlike glob, this knows the same patterns on every system as fnmatch does, such as
 * [[:alpha:]], and a pattern never matches "." or "..". False if out of memory. The
 * caller destroys the result in either case.
 */
bool sh_pathnames_find(const char *pattern, struct sh_pathnames *found);
void sh_pathnames_destroy(struct sh_pathnames *found);

void sh_escape_unclosed_brackets(const char *pattern, char *escaped_pattern);

#endif
