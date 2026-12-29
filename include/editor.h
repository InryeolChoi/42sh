#ifndef EDITOR_H
#define EDITOR_H

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

struct sh_jobs;

#define SH_EDITOR_INTERRUPTED (-2)

enum sh_editor_purpose { SH_EDITOR_COMMAND, SH_EDITOR_CONTINUATION, SH_EDITOR_TEXT };

ssize_t sh_editor_getline(char **line, size_t *capacity,
                          enum sh_editor_purpose purpose, const char *prompt,
                          struct sh_jobs *jobs);

void sh_editor_discard(void);

void sh_editor_init(void);

bool sh_editor_is_vi(void);
void sh_editor_set_vi(bool vi);

void sh_editor_interrupt(int signum);
bool sh_editor_take_interrupt(void);

#endif
