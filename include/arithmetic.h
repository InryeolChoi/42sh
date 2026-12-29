#ifndef ARITHMETIC_H
#define ARITHMETIC_H

#include "shell.h"

#include <inttypes.h>

/*
 * Evaluate an arithmetic expression and put the result in *result.
 *
 * The expression uses the operators of the subject: + - * / % ++ -- < <= >
 * >= == != && || with unary + and -, parentheses, and the constants in
 * decimal, octal and hexadecimal. A variable that is unset or empty counts
 * as zero.
 *
 * Variables are read from state. When assignable is not null, an expression
 * may change a variable and the change is made there; when it is null, an
 * expression that would change one is an error.
 *
 * On failure the function returns false, leaves *result alone and points
 * *error at a message that says what went wrong.
 */
bool sh_arithmetic(const struct sh_state *state, struct sh_state *assignable,
                   const char *expression, intmax_t *result, const char **error);

#endif
