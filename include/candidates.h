#ifndef CANDIDATES_H
#define CANDIDATES_H

#include <stdbool.h>
#include <stddef.h>

struct sh_text {
    char *data;
    size_t length;
    size_t capacity;
    bool failed;
};

void sh_text_append(struct sh_text *text, const char *data, size_t length);

struct sh_candidates {
    char **words;
    size_t count;
    size_t capacity;
    bool failed;
};

void sh_candidates_add(struct sh_candidates *list, const char *word, const char *end);

void sh_candidates_add_matching(struct sh_candidates *list, const char *const *words,
    const char *prefix);

void sh_candidates_sort(struct sh_candidates *list);

size_t sh_candidates_common_length(const struct sh_candidates *list);

void sh_candidates_free(struct sh_candidates *list);

bool sh_starts_with(const char *word, const char *prefix);

#endif
