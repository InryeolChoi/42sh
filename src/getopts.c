#include "input_builtins.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define FAILED 2

struct arguments {
    char *const *items;
    size_t count;
};

/* What was found, for the variables. */
struct finding {
    char name;            /* The option, '?' or ':'. */
    const char *argument; /* For OPTARG, or null to unset it. */
    size_t length;        /* Of that. */
    size_t index;         /* For OPTIND, from 1 on. */
    size_t offset;        /* Of the next option in that argument, or 0. */
    bool ended;
};

static size_t current_index(const struct sh_state *state)
{
    const struct sh_var *var = sh_var_find(state, "OPTIND");
    long value = var && var->has_value ? strtol(var->value, NULL, 10) : 1;

    return value > 0 && value <= INT_MAX ? (size_t)value : 1;
}

/* An option without what the specification asks for, or one that it does not have. */
static void find_error(struct finding *found, bool quiet, bool missing, const char *option)
{
    if (quiet) {
        found->name = missing ? ':' : '?';
        found->argument = option;
        found->length = 1;
        return;
    }
    found->name = '?';
    fprintf(stderr, "42sh: getopts: %s -- %c\n",
        missing ? "option requires an argument" : "illegal option", *option);
}

static struct finding find_option(const char *options, const struct arguments *arguments,
    size_t index, size_t offset)
{
    struct finding found = {.name = '?', .index = index};
    const char *word = index <= arguments->count ? arguments->items[index - 1] : "";
    bool quiet = *options == ':';
    const char *option;
    const char *known;

    if (*word != '-' || !word[1]) {
        found.ended = true;
        return found;
    }
    if (offset == 0 && strcmp(word, "--") == 0) {
        found.index++;
        found.ended = true;
        return found;
    }
    /* The arguments can be others than at the last call. */
    option = word + (offset > 0 && offset < strlen(word) ? offset : 1);
    known = *option == ':' ? NULL : strchr(options + quiet, *option);
    if (option[1])
        found.offset = (size_t)(option + 1 - word);
    else
        found.index++;
    if (!known) {
        find_error(&found, quiet, false, option);
        return found;
    }
    found.name = *option;
    if (known[1] != ':')
        return found;
    if (option[1]) {
        found.argument = option + 1;
        found.index++;
        found.offset = 0;
    } else if (found.index <= arguments->count) {
        found.argument = arguments->items[found.index++ - 1];
    } else {
        find_error(&found, quiet, true, option);
        return found;
    }
    found.length = strlen(found.argument);
    return found;
}

static bool set_variables(struct sh_state *state, const char *name,
    const struct finding *found)
{
    char text[32];
    bool ok = true;

    if (found->argument) {
        char *argument = strndup(found->argument, found->length);

        ok = argument && sh_var_set(state, "OPTARG", argument, false);
        free(argument);
    } else {
        sh_var_unset(state, "OPTARG");
    }
    snprintf(text, sizeof text, "%zu", found->index);
    ok = ok && sh_var_set(state, "OPTIND", text, false)
        && sh_var_writable(state, name) && sh_var_set(state, name, (char[]){found->name, '\0'}, false);
    /* Only now: an assignment to OPTIND starts with a new argument. */
    state->option_offset = found->offset;
    return ok;
}

int sh_getopts_builtin(struct sh_state *state, char *const argv[])
{
    struct arguments arguments = {state->params.items, state->params.count};
    struct finding found;
    size_t first = argv[1] && strcmp(argv[1], "--") == 0 ? 2 : 1;

    if (!argv[first] || !argv[first + 1]) {
        fputs("usage: getopts options name [argument ...]\n", stderr);
        return FAILED;
    }
    if (!sh_name_valid(argv[first + 1])) {
        fprintf(stderr, "42sh: getopts: %s: invalid name\n", argv[first + 1]);
        return FAILED;
    }
    if (argv[first + 2]) {
        arguments = (struct arguments){.items = argv + first + 2};
        while (arguments.items[arguments.count])
            arguments.count++;
    }
    found = find_option(argv[first], &arguments, current_index(state), state->option_offset);
    if (!set_variables(state, argv[first + 1], &found)) {
        fputs("42sh: getopts: cannot assign\n", stderr);
        return FAILED;
    }
    return found.ended;
}
