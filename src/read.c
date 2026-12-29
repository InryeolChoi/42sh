#include "input_builtins.h"
#include "candidates.h"
#include "editor.h"
#include "fatal_signal.h"
#include "jobs.h"
#include "prompt.h"
#include "trap.h"

#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <unistd.h>

#define FAILED 2
#define END_OF_INPUT (-1)
#define READ_ERROR (-2)
#define INTERRUPTED (-3)

/* What was read, and for each byte whether a backslash was before it. */
struct input {
    struct sh_text text;
    struct sh_text quoted;
};

/* A user can interrupt the wait. SIGINT is blocked outside of it. */
static int wait_for_input(const sigset_t *while_waiting)
{
    fd_set ready;

    for (;;) {
        if (sh_editor_take_interrupt())
            return INTERRUPTED;
        FD_ZERO(&ready);
        FD_SET(STDIN_FILENO, &ready);
        if (pselect(STDIN_FILENO + 1, &ready, NULL, NULL, NULL, while_waiting) >= 0)
            return 0;
        /* If it cannot wait, the read tells why. */
        if (errno != EINTR)
            return 0;
    }
}

/* One byte at a time: what is behind the line belongs to others. */
static int next_byte(const sigset_t *while_waiting)
{
    unsigned char byte;
    ssize_t length;

    do {
        if (while_waiting && wait_for_input(while_waiting) == INTERRUPTED)
            return INTERRUPTED;
        sh_fatal_signal_wait_begin();
        length = read(STDIN_FILENO, &byte, 1);
        sh_fatal_signal_wait_end();
    } while (length < 0 && errno == EINTR);
    if (length < 0)
        return READ_ERROR;
    return length == 0 ? END_OF_INPUT : byte;
}

static void add_byte(struct input *input, char byte, bool quoted)
{
    sh_text_append(&input->text, &byte, 1);
    sh_text_append(&input->quoted, quoted ? "q" : " ", 1);
}

/* Read up to the delimiter. Returns 0 there, or why it was not reached. */
static int read_line(struct input *input, int delimiter, bool raw, const char *prompt,
    const sigset_t *while_waiting)
{
    bool quoted = false;

    sh_text_append(&input->text, "", 0);
    sh_text_append(&input->quoted, "", 0);
    while (!input->text.failed && !input->quoted.failed) {
        int byte = next_byte(while_waiting);

        if (byte < 0)
            return byte;
        if (quoted) {
            quoted = false;
            if (byte == '\n') {
                fputs(prompt, stderr);
                continue;
            }
            if (byte != '\0')
                add_byte(input, (char)byte, true);
        } else if (byte == delimiter) {
            return 0;
        } else if (byte == '\\' && !raw) {
            quoted = true;
        } else if (byte != '\0') {
            add_byte(input, (char)byte, false);
        }
    }
    errno = ENOMEM;
    return READ_ERROR;
}

/* Splitting */

static bool separates(const struct input *input, size_t at, const char *separators)
{
    return at < input->text.length && input->quoted.data[at] != 'q'
        && strchr(separators, input->text.data[at]);
}

static bool is_space(const struct input *input, size_t at, const char *separators)
{
    return separates(input, at, separators) && strchr(" \t\n", input->text.data[at]);
}

static size_t skip_spaces(const struct input *input, size_t at, const char *separators)
{
    while (is_space(input, at, separators))
        at++;
    return at;
}

static size_t field_end(const struct input *input, size_t at, const char *separators)
{
    while (at < input->text.length && !separates(input, at, separators))
        at++;
    return at;
}

/* White space around another separator is a part of that. */
static size_t skip_separator(const struct input *input, size_t at, const char *separators)
{
    at = skip_spaces(input, at, separators);
    if (separates(input, at, separators))
        at = skip_spaces(input, at + 1, separators);
    return at;
}

static bool assign(struct sh_state *state, const char *name, const struct input *input,
    size_t begin, size_t end)
{
    char *value = strndup(input->text.data + begin, end - begin);
    bool ok = value && sh_var_writable(state, name) && sh_var_set(state, name, value, false);

    free(value);
    return ok;
}

/* The last name gets all that is left, without white space at the end. */
static bool assign_fields(struct sh_state *state, char *const names[],
    const struct input *input)
{
    const struct sh_var *ifs = sh_var_find(state, "IFS");
    char *separators = strdup(ifs && ifs->has_value ? ifs->value : " \t\n");
    size_t at;
    bool ok = separators != NULL;

    if (!ok)
        return false;
    at = skip_spaces(input, 0, separators);
    for (; ok && *names; names++) {
        size_t end = field_end(input, at, separators);
        size_t next = skip_separator(input, end, separators);

        if (!names[1] && next < input->text.length) {
            end = next = input->text.length;
            while (is_space(input, end - 1, separators))
                end--;
        }
        ok = assign(state, *names, input, at, end);
        at = next;
    }
    free(separators);
    return ok;
}

/* The builtin */

struct options {
    int delimiter;
    bool raw;
};

/* Returns the index of the first name, or 0 after a diagnostic. */
static size_t parse_options(char *const argv[], struct options *options)
{
    size_t i = 1;

    for (; argv[i] && argv[i][0] == '-' && argv[i][1]; i++) {
        if (strcmp(argv[i], "--") == 0)
            return i + 1;
        for (const char *option = argv[i] + 1; *option; option++) {
            if (*option == 'r') {
                options->raw = true;
            } else if (*option == 'd' && (option[1] || argv[i + 1])) {
                const char *text = option[1] ? option + 1 : argv[++i];

                options->delimiter = (unsigned char)*text;
                break;
            } else {
                fputs("usage: read [-r] [-d delimiter] [name ...]\n", stderr);
                return 0;
            }
        }
    }
    return i;
}

static int read_for_user(struct sh_state *state, struct input *input,
    const struct options *options)
{
    sigset_t interrupt;
    sigset_t before;
    char *prompt;
    int result;

    if (!state->interactive)
        return read_line(input, options->delimiter, options->raw, "", NULL);
    prompt = isatty(STDIN_FILENO) ? sh_prompt(state, "PS2") : NULL;
    sigemptyset(&interrupt);
    sigaddset(&interrupt, SIGINT);
    sigprocmask(SIG_BLOCK, &interrupt, &before);
    result = read_line(input, options->delimiter, options->raw, prompt ? prompt : "",
        &before);
    free(prompt);
    sigprocmask(SIG_SETMASK, &before, NULL);
    return result;
}

int sh_read_builtin(struct sh_state *state, char *const argv[])
{
    struct options options = {.delimiter = '\n'};
    struct input input = {0};
    size_t first = parse_options(argv, &options);
    int result;
    bool ok;

    if (first == 0)
        return FAILED;
    for (size_t i = first; argv[i]; i++) {
        if (!sh_name_valid(argv[i])) {
            fprintf(stderr, "42sh: read: %s: invalid name\n", argv[i]);
            return FAILED;
        }
    }
    result = read_for_user(state, &input, &options);
    if (result == INTERRUPTED) {
        fputc('\n', stderr);
        if (state->jobs)
            state->jobs->interruption = sh_trap_is_set(SIGINT) ? 0 : SIGINT;
        result = 128 + SIGINT;
    } else if (result == READ_ERROR) {
        fprintf(stderr, "42sh: read: %s\n", strerror(errno));
        result = FAILED;
    } else {
        ok = argv[first] ? assign_fields(state, argv + first, &input)
                         : assign(state, "REPLY", &input, 0, input.text.length);
        result = result == END_OF_INPUT;
        if (!ok) {
            fputs("42sh: read: cannot assign\n", stderr);
            result = FAILED;
        }
    }
    free(input.text.data);
    free(input.quoted.data);
    return result;
}
