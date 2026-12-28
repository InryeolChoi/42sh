#ifndef EDITOR_H
#define EDITOR_H

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

#define SH_EDITOR_INTERRUPTED (-2)

/* A successful line includes a trailing newline, like getline. */
ssize_t sh_editor_getline(char **line, size_t *capacity, bool continued);
void sh_editor_interrupt(int signum);
bool sh_editor_take_interrupt(void);

#endif
