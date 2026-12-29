#include "pathname.h"

#include <dirent.h>
#include <fnmatch.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

void sh_pathnames_destroy(struct sh_pathnames *found)
{
    for (size_t i = 0; i < found->count; i++)
        free(found->items[i]);
    free(found->items);
    *found = (struct sh_pathnames){0};
}

/* Takes the path, which is null if there was no memory for it. */
static bool add(struct sh_pathnames *found, char *path)
{
    if (path && found->count == found->capacity) {
        size_t capacity = found->capacity ? found->capacity * 2 : 16;
        char **items = realloc(found->items, capacity * sizeof *items);

        if (!items) {
            free(path);
            return false;
        }
        found->items = items;
        found->capacity = capacity;
    }
    if (path)
        found->items[found->count++] = path;
    return path != NULL;
}

/* first and the start of second in a new string. */
static char *join(const char *first, const char *second, size_t length)
{
    size_t used = strlen(first);
    char *text = malloc(used + length + 1);

    if (!text)
        return NULL;
    memcpy(text, first, used);
    memcpy(text + used, second, length);
    text[used + length] = '\0';
    return text;
}

static size_t bracket_expression_length(const char *text)
{
    const char *opening_bracket = text++;

    if (*text == '!' || *text == '^')
        text++;
    for (bool at_first_character = true; *text; at_first_character = false) {
        if (*text == ']' && !at_first_character)
            return (size_t)(text + 1 - opening_bracket);
        if (*text == '[' && text[1] && strchr(":.=", text[1])) {
            const char class_end[] = {text[1], ']', '\0'};
            const char *closing = strstr(text + 2, class_end);

            if (closing) {
                text = closing + 2;
                continue;
            }
        }
        text += *text == '\\' && text[1] ? 2 : 1;
    }
    return 0;
}

void sh_escape_unclosed_brackets(const char *pattern, char *escaped_pattern)
{
    const char *last_closing_bracket = strrchr(pattern, ']');

    while (*pattern) {
        if (*pattern == '\\' && pattern[1]) {
            *escaped_pattern++ = *pattern++;
        } else if (*pattern == '[') {
            size_t length = last_closing_bracket && pattern < last_closing_bracket
                ? bracket_expression_length(pattern) : 0;

            if (length > 0) {
                memcpy(escaped_pattern, pattern, length);
                escaped_pattern += length;
                pattern += length;
                continue;
            }
            *escaped_pattern++ = '\\';
        }
        *escaped_pattern++ = *pattern++;
    }
    *escaped_pattern = '\0';
}

static bool is_pattern(const char *text)
{
    for (; *text; text++) {
        if (*text == '\\' && text[1])
            text++;
        else if (strchr("*?[", *text))
            return true;
    }
    return false;
}

static void remove_backslashes(char *text)
{
    char *end = text;

    for (; *text; text++) {
        if (*text == '\\' && text[1])
            text++;
        *end++ = *text;
    }
    *end = '\0';
}

/* The names in a directory that match, or none if it cannot be read. */
static bool read_names(const char *directory, const char *pattern, struct sh_pathnames *names)
{
    DIR *stream = opendir(*directory ? directory : ".");
    const struct dirent *entry;
    bool ok = true;

    if (!stream)
        return true;
    while (ok && (entry = readdir(stream))) {
        const char *name = entry->d_name;

        if (strcmp(name, ".") != 0 && strcmp(name, "..") != 0
            && fnmatch(pattern, name, FNM_PERIOD) == 0)
            ok = add(names, strdup(name));
    }
    closedir(stream);
    return ok;
}

/* Find what matches the pattern behind path, which is already expanded. */
static bool walk(const char *path, const char *pattern, struct sh_pathnames *found)
{
    size_t slashes = strspn(pattern, "/");
    size_t length = strcspn(pattern + slashes, "/");
    const char *rest = pattern + slashes + length;
    struct sh_pathnames names = {0};
    char *directory = join(path, pattern, slashes);
    char *unescaped_part = join("", pattern + slashes, length);
    char *part = malloc(2 * length + 1);
    bool ok = directory && unescaped_part && part;

    if (ok)
        sh_escape_unclosed_brackets(unescaped_part, part);
    if (ok && length == 0) {
        struct stat status;

        /* Also a link to nothing is there. */
        if (lstat(directory, &status) == 0)
            ok = add(found, strdup(directory));
    } else if (ok && is_pattern(part)) {
        ok = read_names(directory, part, &names);
    } else if (ok) {
        remove_backslashes(part);
        ok = add(&names, part);
        part = NULL;
    }
    for (size_t i = 0; ok && i < names.count; i++) {
        char *next = join(directory, names.items[i], strlen(names.items[i]));

        ok = next && walk(next, rest, found);
        free(next);
    }
    sh_pathnames_destroy(&names);
    free(directory);
    free(unescaped_part);
    free(part);
    return ok;
}

static int compare(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

bool sh_pathnames_find(const char *pattern, struct sh_pathnames *found)
{
    bool ok;

    *found = (struct sh_pathnames){0};
    ok = walk("", pattern, found);
    if (found->count > 1)
        qsort(found->items, found->count, sizeof *found->items, compare);
    return ok;
}
