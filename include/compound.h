#ifndef COMPOUND_H
#define COMPOUND_H

#include "shell.h"

/*
 * Run a compound command without its redirections, which are up to the caller.
 * Returns its status, and in state->jump whether commands are still to be skipped.
 */
int sh_compound_run(struct sh_state *state, const struct sh_node *node);

/* Define the function of the node. Returns the status. */
int sh_compound_define(struct sh_state *state, const struct sh_node *node);

/*
 * After an error that ends a noninteractive shell. An interactive one skips the
 * rest of the commands it has read: a loop or function would go on without what
 * the error was about. Returns the status.
 */
int sh_compound_abandon(struct sh_state *state);

/* A command failed: with errexit that ends the shell, unless it was tested. */
void sh_compound_failed(struct sh_state *state);

/* Notice what interrupts the commands of an interactive shell, after each. */
void sh_compound_check(struct sh_state *state);

/*
 * Around everything that nests commands in the C stack. False, after a
 * diagnostic, if they are nested too deeply; there is nothing to leave then.
 */
bool sh_compound_enter(struct sh_state *state);
void sh_compound_leave(struct sh_state *state);

/* break, continue, return and shift */
int sh_break_builtin(struct sh_state *state, char *const argv[]);
int sh_return_builtin(struct sh_state *state, char *const argv[]);
int sh_shift_builtin(struct sh_state *state, char *const argv[]);

#endif
