#ifndef ALIAS_H
#define ALIAS_H

#include <stdbool.h>
#include <stddef.h>

/*
 * Aliases. The table belongs to the process, so subshells and substitutions
 * inherit it and what they change does not come back.
 */

/* The value of an alias, or null. A call that changes the table ends its life. */
const char *sh_alias_find(const char *name);

/* The names in their order; null behind the last one. */
const char *sh_alias_name(size_t index);

/*
 * Replace the aliases in the source of a command, before it is parsed. Text is
 * replaced as it stands, so a value may hold operators, or open a quote that
 * the rest of the source closes. Source that is incomplete is replaced as far as
 * it can be read.
 *
 * *expanded receives the new text, which the caller frees, or null if there was
 * nothing to replace. False means failure: errno is ENOMEM, or E2BIG if the
 * aliases produce too much text.
 */
bool sh_alias_expand(const char *source, char **expanded);

int sh_alias_builtin(char *const argv[]);
int sh_unalias_builtin(char *const argv[]);

void sh_alias_destroy(void);

#endif
