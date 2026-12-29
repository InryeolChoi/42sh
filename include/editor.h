#ifndef EDITOR_H
#define EDITOR_H

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

struct sh_jobs;

#define SH_EDITOR_INTERRUPTED (-2)

/*
 * A successful line includes a trailing newline, like getline. While waiting
 * for input, changes of jobs are collected but not reported; jobs may be null.
 */
ssize_t sh_editor_getline(char **line, size_t *capacity, bool continued,
                          struct sh_jobs *jobs);
/*
 * Read the user's inputrc and add the keys that Readline has no function for. The
 * history must be ready.
 */
void sh_editor_init(void);

/* The editing mode, which is that of emacs unless the inputrc has another. */
bool sh_editor_is_vi(void);
void sh_editor_set_vi(bool vi);

void sh_editor_interrupt(int signum);
bool sh_editor_take_interrupt(void);

#endif
