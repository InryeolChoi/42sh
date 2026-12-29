#ifndef ARITHMETIC_H
#define ARITHMETIC_H

#include "shell.h"

#include <inttypes.h>

bool sh_evaluate_arithmetic(const struct sh_state *state, struct sh_state *assignable,
                            const char *expression, intmax_t *result, const char **error);

#endif
