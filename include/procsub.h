#ifndef PROCSUB_H
#define PROCSUB_H

#include "shell.h"

/*
 * Process substitution. An unquoted <(list) in a word becomes the path of a
 * descriptor the command reads from, and an unquoted >(list) the path of one
 * it writes to. The list runs in a child that is not a job: it does not
 * change the status, leaves no job behind and gets the default signals.
 *
 * One scope covers one simple command. sh_procsub_scope_begin opens it and
 * sh_procsub_scope_end closes every descriptor made in it, so nothing is left
 * over when the command ends, also when it fails.
 */

/* The scope of one command. It lives in the frame of the caller. */
struct sh_procsub_scope {
    const struct sh_redir *redirs;
    struct sh_procsub_scope *outer;
};

/* Open a scope. redirs are the redirections of the command, if any. */
void sh_procsub_scope_begin(struct sh_procsub_scope *scope,
    const struct sh_redir *redirs);

/* Close the scope and every descriptor in it. */
void sh_procsub_scope_end(struct sh_procsub_scope *scope);

/*
 * Run list in a child and return the path of the descriptor the command
 * uses. The caller frees the path. Null means the substitution failed.
 */
char *sh_procsub_create(const struct sh_state *state, const char *list,
    bool output);

/*
 * The descriptor behind a path made here. False means the path is an
 * ordinary file. *fd receives the descriptor and *output its direction.
 */
bool sh_procsub_descriptor(const char *path, int *fd, bool *output);

/*
 * Is fd one of ours? The user did not open it, so a redirection that names it
 * by number must find it closed.
 */
bool sh_procsub_owns(int fd);

/*
 * If fd is one of ours, move it away from the targets of the redirections. The
 * new number goes to *moved, or -1 if there was nothing to move. False means
 * that no descriptor was left; errno tells why.
 */
bool sh_procsub_yield(const struct sh_redir *redirs, int fd, int *moved);

/* Undo that once fd is free again. The last one moved returns first. */
void sh_procsub_return(int moved, int fd);

/*
 * For the child of a command substitution that evaluates source: close every
 * descriptor but those whose path is in a variable that is exported or that
 * source refers to. Otherwise what it starts could keep a pipe open and delay
 * the end of its file.
 */
void sh_procsub_keep(const struct sh_state *state, const char *source);

#endif
