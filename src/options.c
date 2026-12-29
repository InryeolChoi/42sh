#include "options.h"
#include "editor.h"
#include "jobs.h"
#include "prompt.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* In the order of the names. The editing modes are kept by the editor. */
#define EMACS (-1)
#define VI (-2)

static const struct {
    const char *name;
    char letter;
    int option;
} options[] = {
    {"allexport", 'a', SH_ALLEXPORT}, {"emacs", '\0', EMACS}, {"errexit", 'e', SH_ERREXIT},
    {"hashall", 'h', SH_HASHALL}, {"ignoreeof", '\0', SH_IGNOREEOF},
    {"monitor", 'm', SH_MONITOR}, {"noclobber", 'C', SH_NOCLOBBER},
    {"noexec", 'n', SH_NOEXEC}, {"noglob", 'f', SH_NOGLOB}, {"nolog", '\0', SH_NOLOG},
    {"notify", 'b', SH_NOTIFY}, {"nounset", 'u', SH_NOUNSET},
    {"pipefail", '\0', SH_PIPEFAIL}, {"verbose", 'v', SH_VERBOSE},
    {"vi", '\0', VI}, {"xtrace", 'x', SH_XTRACE},
};
#define COUNT (sizeof options / sizeof *options)

const char *sh_option_name(size_t index)
{
    return index < COUNT ? options[index].name : NULL;
}

void sh_option_letters(const struct sh_state *state, char letters[SH_OPTION_LETTERS])
{
    size_t length = 0;

    if (state->started_interactive)
        letters[length++] = 'i';
    for (size_t i = 0; i < COUNT; i++) {
        if (options[i].letter && (state->options & (unsigned)options[i].option))
            letters[length++] = options[i].letter;
    }
    if (state->reads_input)
        letters[length++] = 's';
    letters[length] = '\0';
}

static bool is_on(const struct sh_state *state, size_t index)
{
    if (options[index].option < 0)
        return sh_editor_is_vi() == (options[index].option == VI);
    return state->options & (unsigned)options[index].option;
}

static bool switch_option(struct sh_state *state, int option, bool on)
{
    if (option < 0) {
        sh_editor_set_vi((option == VI) == on);
        return true;
    }
    if (option == SH_MONITOR && state->jobs && !sh_jobs_set_control(state->jobs, on)) {
        fputs("42sh: set: no job control\n", stderr);
        return false;
    }
    if (option == SH_NOTIFY && state->jobs)
        state->jobs->notify_now = on;
    if (on)
        state->options |= (unsigned)option;
    else
        state->options &= ~(unsigned)option;
    return true;
}

static int list_options(const struct sh_state *state, bool as_input)
{
    for (size_t i = 0; i < COUNT; i++) {
        bool on = is_on(state, i);
        int written = as_input
            ? dprintf(STDOUT_FILENO, "set %co %s\n", on ? '-' : '+', options[i].name)
            : dprintf(STDOUT_FILENO, "%-15s\t%s\n", options[i].name, on ? "on" : "off");

        if (written < 0) {
            fprintf(stderr, "42sh: set: %s\n", strerror(errno));
            return 1;
        }
    }
    return 0;
}

static int switch_name(struct sh_state *state, const char *name, bool on)
{
    /* Another name for the same. */
    if (strcmp(name, "readline") == 0)
        name = "emacs";
    for (size_t i = 0; i < COUNT; i++) {
        if (strcmp(options[i].name, name) == 0)
            return switch_option(state, options[i].option, on) ? 0 : 1;
    }
    fprintf(stderr, "42sh: %s: unknown option\n", name);
    return 2;
}

/* start is null for set, which cannot change how the shell reads commands. */
static int switch_letter(struct sh_state *state, char letter, bool on, struct sh_start *start)
{
    if (start && letter && strchr("cis", letter)) {
        if (letter == 'c')
            start->command = on;
        else if (letter == 'i')
            start->interactive = on;
        else
            start->input = on;
        return 0;
    }
    for (size_t i = 0; i < COUNT; i++) {
        if (options[i].letter == letter)
            return switch_option(state, options[i].option, on) ? 0 : 1;
    }
    fprintf(stderr, "42sh: %c%c: unknown option\n", on ? '-' : '+', letter);
    return 2;
}

int sh_options_take(struct sh_state *state, char *const argv[], size_t *used, bool *operands,
                    struct sh_start *start)
{
    int status = 0;

    *used = 0;
    *operands = false;
    for (; status == 0 && argv[*used]; ++*used) {
        const char *word = argv[*used];
        bool on = *word == '-';

        if (!on && *word != '+')
            return 0;
        if (strcmp(word, "--") == 0) {
            ++*used;
            *operands = true;
            return 0;
        }
        /* An old way to leave the two that print. */
        if (strcmp(word, "-") == 0) {
            ++*used;
            state->options &= ~(unsigned)(SH_VERBOSE | SH_XTRACE);
            return 0;
        }
        for (const char *letter = word + 1; status == 0 && *letter; letter++) {
            if (*letter != 'o')
                status = switch_letter(state, *letter, on, start);
            else if (argv[*used + 1])
                status = switch_name(state, argv[++*used], on);
            else
                status = list_options(state, !on);
        }
    }
    return status;
}

/* Tracing */

static void print_word(FILE *output, const char *word)
{
    static const char plain[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"
                                "0123456789_-+=./,:@%^";

    if (*word && !word[strspn(word, plain)]) {
        fputs(word, output);
        return;
    }
    fputc('\'', output);
    for (; *word; word++) {
        if (*word == '\'')
            fputs("'\\''", output);
        else
            fputc(*word, output);
    }
    fputc('\'', output);
}

/* In one piece, since other processes can write to the same place. */
static void trace(struct sh_state *state, const char *name, char *const words[])
{
    char *text = NULL;
    size_t length = 0;
    char *prompt;
    FILE *output;

    if (!sh_option_on(state, SH_XTRACE))
        return;
    output = open_memstream(&text, &length);
    if (!output)
        return;
    prompt = sh_prompt(state, "PS4");
    fputs(prompt ? prompt : "+ ", output);
    free(prompt);
    if (name)
        fprintf(output, "%s=", name);
    for (size_t i = 0; words[i]; i++) {
        if (i > 0)
            fputc(' ', output);
        if (!name || *words[i])
            print_word(output, words[i]);
    }
    fputc('\n', output);
    if (fclose(output) == 0)
        fputs(text, stderr);
    free(text);
}

void sh_trace(struct sh_state *state, char *const words[])
{
    trace(state, NULL, words);
}

void sh_trace_assignment(struct sh_state *state, const char *name, const char *value)
{
    char *words[] = {(char *)value, NULL};

    trace(state, name, words);
}
