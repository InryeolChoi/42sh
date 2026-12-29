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
    char *path = size ? malloc(size) : NULL;
    char *found = NULL;

    if (path && confstr(_CS_PATH, path, size) > 0 && sh_var_set(&standard, "PATH", path, false))
        found = sh_path_find(&standard, name);
    sh_state_destroy(&standard);
    free(path);
    return found;
}

/* The alias as input that defines it. */
static bool print_alias(const char *name, const char *value)
{
    return dprintf(STDOUT_FILENO, "alias %s=", name) >= 0 && sh_print_quoted(value)
        && dprintf(STDOUT_FILENO, "\n") >= 0;
}

static bool print_kind(const char *name, const char *kind, bool brief)
{
    return dprintf(STDOUT_FILENO, brief ? "%s\n" : "%s is %s\n", name, kind) >= 0;
}

/* 0 if the output was written, otherwise the error that stopped it. */
static int outcome(bool written)
{
    if (written)
        return 0;
    return errno ? errno : EIO;
}

/*
 * Tell what a command name stands for: brief is what would run it, otherwise it is
 * for people. Returns ENOENT if the name is nothing, or the error of a failed write.
 */
static int describe(const struct sh_state *state, const char *name, bool brief,
    bool standard)
{
    const char *alias = sh_alias_find(name);
    const char *hashed = brief || standard ? NULL : sh_hash_peek(state, name);
    char *path;
    bool written;

    if (alias)
        return outcome(brief ? print_alias(name, alias)
                             : dprintf(STDOUT_FILENO, "%s is aliased to `%s'\n", name, alias) >= 0);
    if (sh_reserved_word(name))
        return outcome(print_kind(name, "a shell keyword", brief));
    if (sh_function_find(name))
        return outcome(print_kind(name, "a function", brief));
    if (sh_is_builtin(name))
        return outcome(print_kind(name, "a shell builtin", brief));
    if (hashed)
        return outcome(dprintf(STDOUT_FILENO, "%s is hashed (%s)\n", name, hashed) >= 0);
    path = standard ? sh_standard_path_find(name) : sh_path_find(state, name);
    if (!path)
        return ENOENT;
    written = brief ? dprintf(STDOUT_FILENO, "%s\n", path) >= 0
                    : print_kind(name, path, false);
    free(path);
    return outcome(written);
}

int sh_type_builtin(const struct sh_state *state, char *const argv[])
{
    size_t first = argv[1] && strcmp(argv[1], "--") == 0 ? 2 : 1;
    int status = 0;

    if (!argv[first]) {
        fputs("42sh: type: missing operand\n", stderr);
        return 1;
    }
    for (size_t i = first; argv[i]; i++) {
        int error = describe(state, argv[i], false, false);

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

/* The options of command, and the index of what follows them. */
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

size_t sh_command_prefix(char *const argv[], bool *standard)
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
        int error = describe(state, argv[i], !options.verbose, options.standard);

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
