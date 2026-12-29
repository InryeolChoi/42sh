#include "input_builtins.h"
#include "builtins.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define FAILED 2

struct arguments {
    char *const *items;
    size_t count;
};

struct finding {
    char name;
    const char *argument;
    size_t length;
    size_t index;
    size_t offset;
    bool ended;
};

static size_t current_option_index(const struct sh_state *state)
{
    long value = strtol(sh_var_value(state, "OPTIND", "1"), NULL, 10);

    if (value <= 0 || value > INT_MAX)
        return 1;
    return (size_t)value;
}

static void set_option_error(struct finding *found, bool quiet, bool missing, const char *option)
{
    if (quiet) {
        found->name = missing ? ':' : '?';
        found->argument = option;
        found->length = 1;
        return;
    }
    found->name = '?';
    if (missing)
        fprintf(stderr, "42sh: getopts: option requires an argument -- %c\n", *option);
    else
        fprintf(stderr, "42sh: getopts: illegal option -- %c\n", *option);
}

static struct finding find_option(const char *options, const struct arguments *arguments,
    size_t index, size_t offset)
{
    struct finding found = {.name = '?', .index = index};
    const char *word = "";
    bool quiet = *options == ':';
    const char *option;
    const char *known = NULL;

    if (index <= arguments->count)
        word = arguments->items[index - 1];
    if (*word != '-' || !word[1]) {
        found.ended = true;
        return found;
    }
    if (offset == 0 && strcmp(word, "--") == 0) {
        found.index++;
        found.ended = true;
        return found;
    }
    option = word + 1;
    if (offset > 0 && offset < strlen(word))
        option = word + offset;
    if (*option != ':')
        known = strchr(options + quiet, *option);
    if (option[1])
        found.offset = (size_t)(option + 1 - word);
    else
        found.index++;
    if (!known) {
        set_option_error(&found, quiet, false, option);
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
        set_option_error(&found, quiet, true, option);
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
        && sh_var_is_writable(state, name)
        && sh_var_set(state, name, (char[]){found->name, '\0'}, false);
    state->getopts_offset = found->offset;
    return ok;
}

int sh_getopts_builtin(struct sh_state *state, char *const argv[])
{
    struct arguments arguments = {state->params.items, state->params.count};
    struct finding found;
    size_t first = sh_first_operand(argv);

    if (!argv[first] || !argv[first + 1]) {
        fputs("usage: getopts options name [argument ...]\n", stderr);
        return FAILED;
    }
    if (!sh_is_valid_name(argv[first + 1])) {
        fprintf(stderr, "42sh: getopts: %s: invalid name\n", argv[first + 1]);
        return FAILED;
    }
    if (argv[first + 2]) {
        arguments = (struct arguments){.items = argv + first + 2};
        while (arguments.items[arguments.count])
            arguments.count++;
    }
    found = find_option(argv[first], &arguments, current_option_index(state),
        state->getopts_offset);
    if (!set_variables(state, argv[first + 1], &found)) {
        fputs("42sh: getopts: cannot assign\n", stderr);
        return FAILED;
    }
    return found.ended;
}
