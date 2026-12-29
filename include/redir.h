#ifndef REDIR_H
#define REDIR_H

#include "shell.h"

struct sh_redir_saved;

#define SH_REDIR_EXPANSION 2

int sh_redir_apply(struct sh_state *state, const struct sh_redir *redirs);

int sh_redir_begin(struct sh_state *state, const struct sh_redir *redirs,
    struct sh_redir_saved **saved);

void sh_redir_keep(struct sh_redir_saved *saved);

void sh_redir_restore_all(void);
void sh_redir_enter_child(void);

int sh_redir_end(struct sh_redir_saved *saved);

#endif
