#ifndef COMPLETION_H
#define COMPLETION_H

#include "shell.h"

/*
 * Bind the completion of commands, files and variables to the keys that Readline
 * and the user's inputrc have for completion. state must stay valid.
 */
void sh_completion_install(const struct sh_state *state);

/*
 * What was typed of the command on earlier lines; "" on the first one. It is read
 * at the next completion.
 */
void sh_completion_context(const char *before);

#endif
