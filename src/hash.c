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

static struct entry *entries;
static char *searched;

static const char *value_of_path_variable(const struct sh_state *state)
{
    return sh_var_value(state, "PATH", "/usr/bin:/bin");
}

static bool is_executable_file(const char *path)
{
    struct stat info;

    return access(path, X_OK) == 0 && stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

char *sh_path_find(const struct sh_state *state, const char *name)
{
    const char *path = value_of_path_variable(state);
    size_t name_size = strlen(name);

    if (!*name)
        return NULL;
    if (strchr(name, '/') && !is_executable_file(name))
        return NULL;
    if (strchr(name, '/'))
        return strdup(name);
    for (;;) {
        const char *directory = path;
        size_t length = strcspn(path, ":");
        size_t prefix = length;
        char *full;

        if (length == 0) {
            directory = ".";
            prefix = 1;
        }
        if (prefix > SIZE_MAX - name_size || prefix + name_size > SIZE_MAX - 2)
            return NULL;
        full = malloc(prefix + name_size + 2);
        if (!full)
            return NULL;
        memcpy(full, directory, prefix);
        full[prefix] = '/';
        memcpy(full + prefix + 1, name, name_size + 1);
        if (is_executable_file(full))
            return full;
        free(full);
        if (path[length] == '\0')
            return NULL;
        path += length + 1;
    }
}

static void remove_entry(struct entry **link)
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
        remove_entry(&entries);
    free(searched);
    searched = NULL;
}

static void forget_if_path_changed(const struct sh_state *state)
{
    if (searched && strcmp(searched, value_of_path_variable(state)) != 0)
        sh_hash_destroy();
}

static struct entry **find_entry_link(const char *name)
{
    struct entry **link = &entries;

    while (*link && strcmp((*link)->name, name) < 0)
        link = &(*link)->next;
    return link;
}

static struct entry *find_entry(const char *name)
{
    struct entry *entry = *find_entry_link(name);

    return entry && strcmp(entry->name, name) == 0 ? entry : NULL;
}

static struct entry *add_entry(const struct sh_state *state, const char *name, char *path)
{
    struct entry **link = find_entry_link(name);
    struct entry *entry = calloc(1, sizeof *entry);

    if (!searched)
        searched = strdup(value_of_path_variable(state));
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

static struct entry *find_or_add_entry(const struct sh_state *state, const char *name)
{
    struct entry *entry;
    char *path;

    forget_if_path_changed(state);
    if (strchr(name, '/'))
        return NULL;
    entry = find_entry(name);
    if (entry && is_executable_file(entry->path))
        return entry;
    if (entry)
        remove_entry(find_entry_link(name));
    path = sh_path_find(state, name);
    if (path && *path == '/')
        return add_entry(state, name, path);
    free(path);
    return NULL;
}

const char *sh_hash_remembered_path(const struct sh_state *state, const char *name)
{
    struct entry *entry;

    forget_if_path_changed(state);
    entry = find_entry(name);
    return entry ? entry->path : NULL;
}

const char *sh_hash_find_path(const struct sh_state *state, const char *name)
{
    struct entry *entry = find_or_add_entry(state, name);

    if (!entry)
        return NULL;
    entry->uses++;
    return entry->path;
}

static int print_entries(void)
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

    forget_if_path_changed(state);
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
    if (!*argv && cleared)
        return 0;
    if (!*argv)
        return print_entries();
    for (; *argv; argv++) {
        struct entry *entry;
        char *path;

        if (strchr(*argv, '/') || sh_is_builtin(*argv))
            continue;
        if (find_entry(*argv))
            remove_entry(find_entry_link(*argv));
        entry = find_or_add_entry(state, *argv);
        if (entry)
            continue;
        path = sh_path_find(state, *argv);
        if (!path) {
            fprintf(stderr, "42sh: hash: %s: not found\n", *argv);
            status = 1;
        }
        free(path);
    }
    return status;
}
