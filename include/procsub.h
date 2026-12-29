#ifndef PROCSUB_H
#define PROCSUB_H

#include "shell.h"

struct sh_procsub_scope {
    const struct sh_redir *redirs;
    struct sh_procsub_scope *outer;
};

void sh_procsub_scope_begin(struct sh_procsub_scope *scope,
    const struct sh_redir *redirs);

void sh_procsub_scope_end(struct sh_procsub_scope *scope);

char *sh_procsub_create(const struct sh_state *state, const char *list,
    bool output);

bool sh_procsub_find_fd(const char *path, int *fd, bool *output);

bool sh_procsub_owns_fd(int fd);

bool sh_procsub_move_fd_away(const struct sh_redir *redirs, int fd, int *moved);

void sh_procsub_move_fd_back(int moved, int fd);

void sh_procsub_close_unused(const struct sh_state *state, const char *source);

#endif
