#ifndef REDIR_H
#define REDIR_H

#include "shell.h"

struct sh_redir_saved;

/* An expansion failed, which ends a noninteractive shell; see expansion.h. */
#define SH_REDIR_EXPANSION 2

/*
 * Apply a redirection list in order to the calling process, for use in a
 * child. Returns 0, or after a diagnostic on the current standard error, 1 or
 * SH_REDIR_EXPANSION. Expanding ${name:=word} may assign variables in state.
 * The first failure stops the list; earlier redirections stay in effect.
 *
 * A heredoc body is expanded only when its delimiter was unquoted.
 */
int sh_redir_apply(struct sh_state *state, const struct sh_redir *redirs);

/*
 * The same for a process that must undo it, such as the shell running a
 * builtin. On success *saved goes to exactly one sh_redir_end call. On failure
 * every descriptor is already restored and *saved is null.
 * Flush stdio output before both calls, or it reaches the wrong file.
 */
int sh_redir_begin(struct sh_state *state, const struct sh_redir *redirs,
    struct sh_redir_saved **saved);

/* Instead of sh_redir_end: what was applied stays. Accepts null. */
void sh_redir_keep(struct sh_redir_saved *saved);

void sh_redir_restore_all(void);
void sh_redir_enter_child(void);

/* Restore and release; accepts null. Returns 1 if a descriptor was lost. */
int sh_redir_end(struct sh_redir_saved *saved);

#endif
