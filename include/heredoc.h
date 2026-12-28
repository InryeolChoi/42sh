#ifndef HEREDOC_H
#define HEREDOC_H

#include "shell.h"

enum sh_parse_result sh_read_heredocs(struct sh_node *node, FILE *source, bool interactive);
char *sh_expand_heredoc(const struct sh_state *state, const char *source);

#endif
