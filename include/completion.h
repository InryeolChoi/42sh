#ifndef COMPLETION_H
#define COMPLETION_H

#include "shell.h"

void sh_completion_install(const struct sh_state *state);

void sh_completion_context(const char *before);

#endif
