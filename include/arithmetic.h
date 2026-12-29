#ifndef ARITHMETIC_H
#define ARITHMETIC_H

#include "shell.h"

#include <inttypes.h>

bool sh_arithmetic(struct sh_state *state, const char *expression, intmax_t *result);

#endif
