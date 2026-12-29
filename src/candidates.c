#include "candidates.h"

#include <stdlib.h>
#include <string.h>

void sh_text_append(struct sh_text *text, const char *data, size_t length)
{
    if (text->failed)
        return;
    if (length >= text->capacity - text->length || !text->data) {
        size_t capacity = (text->length + length + 1) * 2;
        char *grown = realloc(text->data, capacity);

        if (!grown) {
            text->failed = true;
            return;
        }
        text->data = grown;
        text->capacity = capacity;
    }
    memcpy(text->data + text->length, data, length);
    text->length += length;
    text->data[text->length] = '\0';
}

void sh_candidates_free(struct sh_candidates *list)
{
    for (size_t i = 0; i < list->count; i++)
        free(list->words[i]);
    free(list->words);
    *list = (struct sh_candidates){0};
}

bool sh_starts_with(const char *word, const char *prefix)
{
    return strncmp(word, prefix, strlen(prefix)) == 0;
}

void sh_candidates_add(struct sh_candidates *list, const char *word, const char *end)
{
    struct sh_text copy = {0};

    if (list->failed)
        return;
    /* One more for the null that ends the list, and one for the common part. */
    if (list->count + 2 >= list->capacity) {
        size_t capacity = list->capacity ? list->capacity * 2 : 32;
        char **grown = realloc(list->words, capacity * sizeof *grown);

        if (!grown) {
            list->failed = true;
            return;
        }
        list->words = grown;
        list->capacity = capacity;
    }
    sh_text_append(&copy, word, strlen(word));
    sh_text_append(&copy, end, strlen(end));
    if (copy.failed) {
        free(copy.data);
        list->failed = true;
        return;
    }
    list->words[list->count++] = copy.data;
}

static int by_name(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

void sh_candidates_sort(struct sh_candidates *list)
{
    size_t kept = 0;

    if (list->count == 0)
        return;
    qsort(list->words, list->count, sizeof *list->words, by_name);
    for (size_t i = 1; i < list->count; i++) {
        if (strcmp(list->words[kept], list->words[i]) == 0)
            free(list->words[i]);
        else
            list->words[++kept] = list->words[i];
    }
    list->count = kept + 1;
}

size_t sh_candidates_common(const struct sh_candidates *list)
{
    const char *first = list->words[0];
    size_t length = strlen(first);

    for (size_t i = 1; i < list->count; i++) {
        size_t same = 0;

        while (same < length && first[same] == list->words[i][same])
            same++;
        if (same < length) {
            /* A byte of UTF-8 that continues a character is 10xxxxxx. */
            while (same > 0 && (((unsigned char)first[same] & 0xC0) == 0x80
                || ((unsigned char)list->words[i][same] & 0xC0) == 0x80))
                same--;
            length = same;
        }
    }
    return length;
}

void sh_candidates_add_matching(struct sh_candidates *list, const char *const *words,
    const char *prefix)
{
    for (; *words; words++) {
        if (sh_starts_with(*words, prefix))
            sh_candidates_add(list, *words, "");
    }
}
