#ifndef HEREDOC_H
#define HEREDOC_H

#include "shell.h"

struct sh_pending_heredoc {
    char *body;
    bool expand;
    bool strip;
    struct sh_pending_heredoc *next;
};

struct sh_heredocs {
    size_t count;
    struct sh_pending_heredoc *head;
    struct sh_pending_heredoc *tail;
};

enum sh_parse_result sh_collect_heredocs(struct sh_heredocs *docs,
    const struct sh_tokens *tokens, FILE *source, bool interactive);
enum sh_parse_result sh_attach_heredocs(struct sh_node *node, const struct sh_heredocs *docs);
void sh_heredocs_destroy(struct sh_heredocs *docs);
char *sh_expand_heredoc(struct sh_state *state, const char *source);

/* The delimiter of a here-document: the word without its quotes. The
   caller provides the buffer, which holds strlen(raw) + 1 bytes. */
size_t sh_heredoc_delimiter(const char *raw, char *out);

#endif
