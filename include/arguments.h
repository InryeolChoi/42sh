#ifndef ARGUMENTS_H
#define ARGUMENTS_H

#include "candidates.h"
#include "shell.h"

/* An argument to complete and what stands before it, without quotes. */
struct sh_argument {
    const char *command;
    const char *operand;  /* The first word that is no option, or null. */
    const char *previous; /* The word before, or null if that is the command. */
    const char *word;
    bool options_ended;   /* By "--". */
};

/* What else can stand there. */
enum sh_argument_kind {
    SH_ARGUMENT_LISTED, /* Only what is in the list. */
    SH_ARGUMENT_FILE,
    SH_ARGUMENT_DIRECTORY,
    SH_ARGUMENT_COMMAND
};

/* Add what the command takes there, apart from what the result says. */
enum sh_argument_kind sh_argument_complete(const struct sh_state *state,
    const struct sh_argument *argument, struct sh_candidates *list);

/* Does the command run another one, which its operands name, as env does? */
bool sh_argument_runs_command(const char *command);

#endif
