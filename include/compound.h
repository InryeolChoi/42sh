#ifndef COMPOUND_H
#define COMPOUND_H

#include "shell.h"

int sh_compound_run(struct sh_state *state, const struct sh_node *node);

int sh_compound_define(struct sh_state *state, const struct sh_node *node);

int sh_compound_abandon(struct sh_state *state);

void sh_compound_failed(struct sh_state *state);

void sh_compound_check(struct sh_state *state);

bool sh_compound_enter(struct sh_state *state);
void sh_compound_leave(struct sh_state *state);

int sh_break_builtin(struct sh_state *state, char *const argv[]);
int sh_return_builtin(struct sh_state *state, char *const argv[]);
int sh_shift_builtin(struct sh_state *state, char *const argv[]);

#endif
