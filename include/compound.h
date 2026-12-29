#ifndef COMPOUND_H
#define COMPOUND_H

#include "shell.h"

int sh_run_compound(struct sh_state *state, const struct sh_node *node);

int sh_define_function(const struct sh_state *state, const struct sh_node *node);

int sh_stop_after_error(struct sh_state *state);

void sh_apply_errexit(struct sh_state *state);

void sh_handle_interruption(struct sh_state *state);

bool sh_nesting_enter(struct sh_state *state);
void sh_nesting_leave(struct sh_state *state);

int sh_break_builtin(struct sh_state *state, char *const argv[]);
int sh_return_builtin(struct sh_state *state, char *const argv[]);
int sh_shift_builtin(struct sh_state *state, char *const argv[]);

#endif
