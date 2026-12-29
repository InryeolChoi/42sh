#ifndef EXPANSION_H
#define EXPANSION_H

#include "shell.h"

/*
 * Expansion of raw words, whose quotes and escapes are still in place.
 *
 * Every function prints its own diagnostic on failure. A failed expansion,
 * including ${name:?word}, must not run the command, and POSIX has a
 * noninteractive shell exit; both are up to the caller. Variables assigned by
 * ${name:=word} before the failure stay assigned.
 *
 * sh_expand_heredoc does the same as sh_expand_string for the body of a
 * here-document. sh_expand_word is sh_expand_string for a read-only state:
 * there, a ${name:=word} that has to assign fails.
 *
 * Command substitutions run in a child, so they never change the state. Where
 * there is a status argument, it receives the status of the last one unless it
 * is null; without any substitution it is left alone.
 */

struct sh_fields {
    char **items; /* Null-terminated once anything has been expanded. */
    size_t count;
    size_t capacity;
};

/*
 * Command words: tilde, parameters, field splitting by IFS, pathnames, quote
 * removal. Appends any number of fields, perhaps none. Start with a zeroed
 * vector and destroy it after success or failure.
 */
bool sh_expand_fields(struct sh_state *state, const char *raw,
    struct sh_fields *fields, int *status);
void sh_fields_destroy(struct sh_fields *fields);

/* One string without splitting or pathnames, as for a redirection operand. */
char *sh_expand_string(struct sh_state *state, const char *raw);

/* The pattern of a case item, for fnmatch: quoted bytes are escaped. */
char *sh_expand_pattern(struct sh_state *state, const char *raw);

/* As sh_expand_string for the part of an assignment after =, with a tilde also allowed
 * after each unquoted colon. */
char *sh_expand_assignment(struct sh_state *state, const char *raw,
    int *status);

/* An argument name=word of export: appends one field, its value expanded as an
 * assignment. raw must contain an equals sign after a plain name. */
bool sh_expand_declaration(struct sh_state *state, const char *raw,
    struct sh_fields *fields);

#endif
