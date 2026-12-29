#ifndef CANDIDATES_H
#define CANDIDATES_H

#include <stdbool.h>
#include <stddef.h>

/* Text that grows. After a failure, appending does nothing. */
struct sh_text {
    char *data;
    size_t length;
    size_t capacity;
    bool failed;
};

void sh_text_append(struct sh_text *text, const char *data, size_t length);

/* What a word can be completed to. */
struct sh_candidates {
    char **words;
    size_t count;
    size_t capacity;
    bool failed;
};

/* Add word with end behind it. */
void sh_candidates_add(struct sh_candidates *list, const char *word, const char *end);

/* Add each word of the null-terminated list that begins with prefix. */
void sh_candidates_add_matching(struct sh_candidates *list, const char *const *words,
    const char *prefix);

/* Order them and leave each once. */
void sh_candidates_sort(struct sh_candidates *list);

/* How many bytes all have in common, without a part of a character. */
size_t sh_candidates_common(const struct sh_candidates *list);

void sh_candidates_free(struct sh_candidates *list);

bool sh_starts_with(const char *word, const char *prefix);

#endif
