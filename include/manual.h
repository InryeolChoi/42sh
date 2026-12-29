#ifndef MANUAL_H
#define MANUAL_H

#include "candidates.h"
#include "shell.h"

/*
 * The manual pages that are installed tell what a command takes, without running
 * it. They are looked for in MANPATH, beside the directories of PATH and in the
 * usual places.
 */

/*
 * Add the options that begin with prefix. subcommand can be null; the page of
 * git-commit is that of "git commit".
 */
void sh_manual_options(const struct sh_state *state, const char *command,
    const char *subcommand, const char *prefix, struct sh_candidates *list);

/* Add the subcommands that have a page of their own. */
void sh_manual_subcommands(const struct sh_state *state, const char *command,
    const char *prefix, struct sh_candidates *list);

/* Add the options that the source of a page describes. */
void sh_manual_parse(char *source, const char *prefix, struct sh_candidates *list);

#endif
