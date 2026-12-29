#include "command.h"
#include "alias.h"
#include "builtins.h"
#include "function.h"
#include "hash.h"
#include "position.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

char *sh_standard_path_find(const char *name)
{
    struct sh_state standard = {0};
    size_t size = confstr(_CS_PATH, NULL, 0);
    char *path = NULL;
    char *found = NULL;

    if (size > 0)
        path = malloc(size);
    if (path && confstr(_CS_PATH, path, size) > 0 && sh_var_set(&standard, "PATH", path, false))
        found = sh_path_find(&standard, name);
    sh_state_destroy(&standard);
    free(path);
    return found;
}

static bool print_alias(const char *name, const char *value)
{
    return dprintf(STDOUT_FILENO, "alias %s=", name) >= 0 && sh_print_quoted(value)
        && dprintf(STDOUT_FILENO, "\n") >= 0;
}

static bool print_command_kind(const char *name, const char *kind, bool brief)
{
    if (brief)
        return dprintf(STDOUT_FILENO, "%s\n", name) >= 0;
    return dprintf(STDOUT_FILENO, "%s is %s\n", name, kind) >= 0;
}

static int outcome(bool written)
{
    if (written)
        return 0;
    return errno ? errno : EIO;
}

static int describe_command(const struct sh_state *state, const char *name, bool brief,
    bool standard)
{
    const char *alias = sh_alias_find(name);
    const char *hashed = NULL;
    char *path;
    bool written;

    if (!brief && !standard)
        hashed = sh_hash_remembered_path(state, name);
    if (alias && brief)
        return outcome(print_alias(name, alias));
    if (alias)
        return outcome(dprintf(STDOUT_FILENO, "%s is aliased to `%s'\n", name, alias) >= 0);
    if (sh_is_reserved_word(name))
        return outcome(print_command_kind(name, "a shell keyword", brief));
    if (sh_function_find(name))
        return outcome(print_command_kind(name, "a function", brief));
    if (sh_is_builtin(name))
        return outcome(print_command_kind(name, "a shell builtin", brief));
    if (hashed)
        return outcome(dprintf(STDOUT_FILENO, "%s is hashed (%s)\n", name, hashed) >= 0);
    if (standard)
        path = sh_standard_path_find(name);
    else
        path = sh_path_find(state, name);
    if (!path)
        return ENOENT;
    if (brief)
        written = dprintf(STDOUT_FILENO, "%s\n", path) >= 0;
    else
        written = print_command_kind(name, path, false);
    free(path);
    return outcome(written);
}

int sh_type_builtin(const struct sh_state *state, char *const argv[])
{
    int status = 0;

    for (size_t i = sh_first_operand(argv); argv[i]; i++) {
        int error = describe_command(state, argv[i], false, false);

        if (error == ENOENT) {
            fprintf(stderr, "42sh: type: %s: not found\n", argv[i]);
            status = 1;
        } else if (error) {
            fprintf(stderr, "42sh: type: write error: %s\n", strerror(error));
            status = 1;
        }
    }
    return status;
}

struct options {
    bool standard;
    bool brief;
    bool verbose;
    bool wrong;
    size_t end;
};

static struct options parse_options(char *const argv[])
{
    struct options options = {.end = 1};

    for (; argv[options.end]; options.end++) {
        const char *word = argv[options.end];

        if (*word != '-' || !word[1])
            break;
        if (strcmp(word, "--") == 0) {
            options.end++;
            break;
        }
        while (*++word) {
            options.standard = options.standard || *word == 'p';
            options.brief = options.brief || *word == 'v';
            options.verbose = options.verbose || *word == 'V';
            options.wrong = options.wrong || !strchr("pvV", *word);
        }
    }
    return options;
}

size_t sh_command_name_index(char *const argv[], bool *standard)
{
    struct options options = parse_options(argv);

    if (options.wrong || options.brief || options.verbose || !argv[options.end])
        return 0;
    *standard = *standard || options.standard;
    return options.end;
}

int sh_command_builtin(const struct sh_state *state, char *const argv[])
{
    struct options options = parse_options(argv);
    int status = 0;

    if (options.wrong) {
        fputs("usage: command [-p] [-v|-V] [name [argument ...]]\n", stderr);
        return 2;
    }
    for (size_t i = options.end; argv[i]; i++) {
        int error = describe_command(state, argv[i], !options.verbose, options.standard);

        if (error == 0)
            continue;
        if (error == ENOENT && options.verbose)
            fprintf(stderr, "42sh: command: %s: not found\n", argv[i]);
        else if (error != ENOENT)
            fprintf(stderr, "42sh: command: write error: %s\n", strerror(error));
        status = 1;
    }
    return status;
}
