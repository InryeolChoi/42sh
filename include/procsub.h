#ifndef PROCSUB_H
#define PROCSUB_H

#include "shell.h"

/*
 * Process substitution. An unquoted <(list) in a word becomes the path of a
 * descriptor the command reads from, and an unquoted >(list) the path of one
 * it writes to. The list runs in a child that is not a job: it does not
 * change the status, leaves no job behind and gets the default signals.
 *
 * One scope covers one simple command. sh_procsub_begin opens it and
 * sh_procsub_end closes every descriptor made in it, so nothing is left over
 * when the command ends, also when it fails.
 */

/* Open a scope. redirs are the redirections of the command, if any. */
void sh_procsub_begin(const struct sh_redir *redirs);

/* Close the scope and every descriptor in it. */
void sh_procsub_end(void);

/*
 * Run list in a child and return the path of the descriptor the command
 * uses. The caller frees the path. Null means the substitution failed.
 */
char *sh_procsub_create(const struct sh_state *state, const char *list,
    bool output);

/*
 * The descriptor behind a path made here. False means the path is an
 * ordinary file. *fd receives the descriptor and *write its direction.
 */
bool sh_procsub_descriptor(const char *path, int *fd, bool *write);

#endif
