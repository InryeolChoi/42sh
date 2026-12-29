#ifndef OPTIONS_H
#define OPTIONS_H

#include "shell.h"

enum sh_option {
    SH_ALLEXPORT = 1 << 0,
    SH_NOTIFY = 1 << 1,
    SH_NOCLOBBER = 1 << 2,
    SH_ERREXIT = 1 << 3,
    SH_NOGLOB = 1 << 4,
    SH_HASHALL = 1 << 5,
    SH_MONITOR = 1 << 6,
    SH_NOEXEC = 1 << 7,
    SH_NOUNSET = 1 << 8,
    SH_VERBOSE = 1 << 9,
    SH_XTRACE = 1 << 10,
    SH_IGNOREEOF = 1 << 11,
    SH_NOLOG = 1 << 12,
    SH_PIPEFAIL = 1 << 13
};

#define SH_OPTION_LETTERS 16

static inline bool sh_option_on(const struct sh_state *state, enum sh_option option)
{
    return state->options & option;
}

void sh_option_letters(const struct sh_state *state, char letters[SH_OPTION_LETTERS]);

struct sh_start {
    bool command;
    bool input;
    bool interactive;
};

int sh_options_parse(struct sh_state *state, char *const argv[], size_t *used, bool *operands,
                     struct sh_start *start);

const char *sh_option_name(size_t index);

void sh_trace(struct sh_state *state, char *const words[]);

void sh_trace_assignment(struct sh_state *state, const char *name, const char *value);

#endif
