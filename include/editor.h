#ifndef EDITOR_H
#define EDITOR_H

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

struct sh_jobs;

#define SH_EDITOR_INTERRUPTED (-2)

/* What a line is for: a command, more of one, or the text of a here-document. */
enum sh_editor_purpose { SH_EDITOR_COMMAND, SH_EDITOR_CONTINUATION, SH_EDITOR_TEXT };

/*
 * A successful line includes a trailing newline, like getline. While waiting
 * for input, which need not be a terminal, changes of jobs are collected but not reported; jobs may be null.
 */
ssize_t sh_editor_getline(char **line, size_t *capacity,
                          enum sh_editor_purpose purpose, const char *prompt,
                          struct sh_jobs *jobs);

/*
 * Drop the lines that were pasted together with the last one. Otherwise the next
 * calls return them, without a prompt.
 */
void sh_editor_discard(void);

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
