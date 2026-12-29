#ifndef SH_HISTORY_H
#define SH_HISTORY_H

#include "shell.h"

bool sh_history_init(const struct sh_state *state);

bool sh_history_save(void);

void sh_history_destroy(void);

int sh_history_next_number(void);

void sh_history_add(const char *command);

enum sh_history_result {
    SH_HISTORY_UNCHANGED,
    SH_HISTORY_EXPANDED,
    SH_HISTORY_PRINT_ONLY,
    SH_HISTORY_ERROR
};

enum sh_history_result sh_history_expand(const char *before, const char *line,
    char **expanded);

typedef int sh_history_runner(struct sh_state *state, const char *source);

int sh_history_fc(struct sh_state *state, char *const argv[],
    sh_history_runner *run);

#endif
