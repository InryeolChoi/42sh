#ifndef STARTUP_H
#define STARTUP_H

#include "shell.h"

bool sh_startup_variables(struct sh_state *state);

void sh_startup_file(struct sh_state *state);

#endif
