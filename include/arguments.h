#ifndef ARGUMENTS_H
#define ARGUMENTS_H

#include "candidates.h"
#include "shell.h"

struct sh_argument {
    const char *command;
    const char *operand;
    const char *previous;
    const char *word;
    bool options_ended;
};

enum sh_argument_kind {
    SH_ARGUMENT_LISTED,
    SH_ARGUMENT_FILE,
    SH_ARGUMENT_DIRECTORY,
    SH_ARGUMENT_COMMAND
};

enum sh_argument_kind sh_argument_complete(const struct sh_state *state,
    const struct sh_argument *argument, struct sh_candidates *list);

bool sh_argument_runs_command(const char *command);

#endif
