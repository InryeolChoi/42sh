#include "hash.h"
#include "builtins.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

struct entry {
    char *name;
    char *path;
    unsigned long uses;
    struct entry *next;
};

/* Sorted by name. */
static struct entry *entries;
/* The value of PATH the entries were found with. */
static char *searched;

static const char *path_value(const struct sh_state *state)
{
    const struct sh_var *path = sh_var_find(state, "PATH");

    return path && path->has_value ? path->value : "/usr/bin:/bin";
}

static bool is_program(const char *path)
{
    struct stat info;

    return access(path, X_OK) == 0 && stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

char *sh_path_find(const struct sh_state *state, const char *name)
{
    const char *path = path_value(state);
    size_t name_size = strlen(name);

    if (!*name)
        return NULL;
    if (strchr(name, '/'))
        return is_program(name) ? strdup(name) : NULL;
    for (;;) {
        const char *separator = strchr(path, ':');
        size_t length = separator ? (size_t)(separator - path) : strlen(path);
        const char *directory = length ? path : ".";
        size_t prefix = length ? length : 1;
        char *full;

        if (prefix > SIZE_MAX - name_size || prefix + name_size > SIZE_MAX - 2)
            return NULL;
        full = malloc(prefix + name_size + 2);
        if (!full)
            return NULL;
        memcpy(full, directory, prefix);
        full[prefix] = '/';
        memcpy(full + prefix + 1, name, name_size + 1);
        if (is_program(full))
            return full;
        free(full);
        if (!separator)
            return NULL;
        path = separator + 1;
    }
}

static void remove_at(struct entry **link)
{
    struct entry *entry = *link;

    *link = entry->next;
    free(entry->name);
    free(entry->path);
    free(entry);
}

void sh_hash_destroy(void)
{
    while (entries)
        remove_at(&entries);
    free(searched);
    searched = NULL;
}

/* Forget everything if PATH is another one now. */
static void follow_path(const struct sh_state *state)
{
    if (searched && strcmp(searched, path_value(state)) != 0)
        sh_hash_destroy();
}

static struct entry **find_link(const char *name)
{
    struct entry **link = &entries;

    while (*link && strcmp((*link)->name, name) < 0)
        link = &(*link)->next;
    return link;
}

static struct entry *find(const char *name)
{
    struct entry *entry = *find_link(name);

    return entry && strcmp(entry->name, name) == 0 ? entry : NULL;
}

/* Remember name, which is not in the table, and take over the path. */
static struct entry *add(const struct sh_state *state, const char *name, char *path)
{
    struct entry **link = find_link(name);
    struct entry *entry = calloc(1, sizeof *entry);

    if (!searched)
        searched = strdup(path_value(state));
    if (entry)
        entry->name = strdup(name);
    if (!searched || !entry || !entry->name) {
        free(entry);
        free(path);
        return NULL;
    }
    entry->path = path;
    entry->next = *link;
    *link = entry;
    return entry;
}

/* The entry of a name, new if need be. Null if there is no path to remember. */
static struct entry *lookup(const struct sh_state *state, const char *name)
{
    struct entry *entry;
    char *path;

    follow_path(state);
    if (strchr(name, '/'))
        return NULL;
    entry = find(name);
    if (entry && is_program(entry->path))
        return entry;
    if (entry)
        remove_at(find_link(name));
    path = sh_path_find(state, name);
    if (path && *path == '/')
        return add(state, name, path);
    free(path);
    return NULL;
}

const char *sh_hash_peek(const struct sh_state *state, const char *name)
{
    struct entry *entry;

    follow_path(state);
    entry = find(name);
    return entry ? entry->path : NULL;
}

const char *sh_hash_use(const struct sh_state *state, const char *name)
{
    struct entry *entry = lookup(state, name);

    if (!entry)
        return NULL;
    entry->uses++;
    return entry->path;
}

static int list(void)
{
    if (!entries)
        return dprintf(STDOUT_FILENO, "hash: hash table empty\n") < 0;
    if (dprintf(STDOUT_FILENO, "hits\tcommand\n") < 0)
        return 1;
    for (struct entry *entry = entries; entry; entry = entry->next) {
        if (dprintf(STDOUT_FILENO, "%4lu\t%s\n", entry->uses, entry->path) < 0)
            return 1;
    }
    return 0;
}

int sh_hash_builtin(const struct sh_state *state, char *const argv[])
{
    bool cleared = false;
    int status = 0;

    follow_path(state);
    for (argv++; *argv && **argv == '-'; argv++) {
        if (strcmp(*argv, "--") == 0) {
            argv++;
            break;
        }
        if (strcmp(*argv, "-r") != 0) {
            fputs("usage: hash [-r] [name ...]\n", stderr);
            return 2;
        }
        sh_hash_destroy();
        cleared = true;
    }
    if (!*argv)
        return cleared ? 0 : list();
    for (; *argv; argv++) {
        struct entry *entry;
        char *path;

        if (strchr(*argv, '/') || sh_is_builtin(*argv))
            continue;
        /* Asked for by name, it is searched again. */
        if (find(*argv))
            remove_at(find_link(*argv));
        entry = lookup(state, *argv);
        path = entry ? NULL : sh_path_find(state, *argv);
        if (!entry && !path) {
            fprintf(stderr, "42sh: hash: %s: not found\n", *argv);
            status = 1;
        }
        free(path);
    }
    return status;
}
