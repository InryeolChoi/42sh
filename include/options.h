#ifndef OPTIONS_H
#define OPTIONS_H

#include "shell.h"

/* The options of set, in sh_state.options. */
enum sh_option {
    SH_ALLEXPORT = 1 << 0,
    SH_NOTIFY = 1 << 1,
    SH_NOCLOBBER = 1 << 2,
    SH_ERREXIT = 1 << 3,
    SH_NOGLOB = 1 << 4,
    SH_HASHALL = 1 << 5, /* Without an effect: commands are remembered as they run. */
    SH_MONITOR = 1 << 6,
    SH_NOEXEC = 1 << 7,
    SH_NOUNSET = 1 << 8,
    SH_VERBOSE = 1 << 9,
    SH_XTRACE = 1 << 10,
    SH_IGNOREEOF = 1 << 11,
    SH_NOLOG = 1 << 12, /* Without an effect: functions are always in the history. */
    SH_PIPEFAIL = 1 << 13
};

/* Enough for all of the letters and a null byte. */
#define SH_OPTION_LETTERS 16

static inline bool sh_option_on(const struct sh_state *state, enum sh_option option)
{
    return state->options & option;
}

/* The options with a letter, as in $-. */
void sh_option_letters(const struct sh_state *state, char letters[SH_OPTION_LETTERS]);

/* How a shell was started, besides the options that set knows. */
struct sh_start {
    bool command;     /* -c */
    bool input;       /* -s */
    bool interactive; /* -i */
};

/*
 * Take the options at the start of argv, which is null terminated: -e, +e, -o name
 * and so on, up to an operand or "--". *used is the number of arguments taken, and
 * *operands whether the others are to replace the positional parameters even if there
 * are none. With start -c, -i and -s are allowed, too. The status is 0, or 2 after a diagnostic.
 */
int sh_options_take(struct sh_state *state, char *const argv[], size_t *used, bool *operands,
                    struct sh_start *start);

/* The names for set -o and set +o, or null. */
const char *sh_option_name(size_t index);

/* With xtrace, print words as a command on the standard error. */
void sh_trace(struct sh_state *state, char *const words[]);

/* The same for one assignment. */
void sh_trace_assignment(struct sh_state *state, const char *name, const char *value);

#endif
