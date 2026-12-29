#ifndef HASH_H
#define HASH_H

#include "shell.h"

/*
 * The paths of commands that were found through PATH. The table belongs to the
 * process and is valid for one value of PATH: it is empty once state has
 * another one. Names with a slash, and paths that are not absolute and so depend
 * on the directory, are not remembered.
 */

/*
 * Search PATH for an executable file, without the table. A name with a slash is
 * a path itself. The caller frees the result; null means there is none.
 */
char *sh_path_find(const struct sh_state *state, const char *name);

/* The remembered path or null. It is not checked, and the use not counted. */
const char *sh_hash_peek(const struct sh_state *state, const char *name);

/*
 * The path to run name with, searched again if the remembered file is gone, or
 * null if the caller has to search. A later call ends the life of the result.
 */
const char *sh_hash_use(const struct sh_state *state, const char *name);

int sh_hash_builtin(const struct sh_state *state, char *const argv[]);

void sh_hash_destroy(void);

#endif
