#ifndef MANUAL_H
#define MANUAL_H

#include "candidates.h"
#include "shell.h"

void sh_manual_options(const struct sh_state *state, const char *command,
    const char *subcommand, const char *prefix, struct sh_candidates *list);

void sh_manual_subcommands(const struct sh_state *state, const char *command,
    const char *prefix, struct sh_candidates *list);

void sh_manual_parse(char *source, const char *prefix, struct sh_candidates *list);

#endif
