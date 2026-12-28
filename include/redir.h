#ifndef REDIR_H
#define REDIR_H

#include "shell.h"

struct sh_redir_saved;

/*
 * Apply a redirection list in order to the calling process, for use in a
 * child. Returns 0, or 1 after a diagnostic on the current standard error.
 * The first failure stops the list; earlier redirections stay in effect.
 *
 * Heredoc text is written as given, so any expansion of the body must have
 * been done already. The delimiter word is ignored.
 */
int sh_redir_apply(const struct sh_state *state, const struct sh_redir *redirs);

/*
 * The same for a process that must undo it, such as the shell running a
 * builtin. On success *saved goes to exactly one sh_redir_end call. On failure
 * every descriptor is already restored and *saved is null.
 * Flush stdio output before both calls, or it reaches the wrong file.
 */
int sh_redir_begin(const struct sh_state *state, const struct sh_redir *redirs,
    struct sh_redir_saved **saved);

/* Restore and release; accepts null. Returns 1 if a descriptor was lost. */
int sh_redir_end(struct sh_redir_saved *saved);

#endif
