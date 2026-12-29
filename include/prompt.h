#ifndef PROMPT_H
#define PROMPT_H

#include "shell.h"

/*
 * What to print before a line: the value of PS1, PS2 or PS4 after the expansion of
 * parameters, commands and arithmetic, in which quotes have no meaning. Neither the
 * status nor what is traced changes by it. Null only if out of memory; the caller
 * frees it.
 */
char *sh_prompt(struct sh_state *state, const char *name);

#endif
