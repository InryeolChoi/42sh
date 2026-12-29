#ifndef PIPELINE_H
#define PIPELINE_H

#include "shell.h"

int sh_run_pipeline(struct sh_state *state, const struct sh_node *node, bool foreground);

#endif
