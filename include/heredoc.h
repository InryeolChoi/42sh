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

/* Read a line as getline does. Negative at the end or if there is none. */
typedef ssize_t (*sh_line_reader)(char **line, size_t *capacity, void *context);

/* Read the bodies that are missing in docs. INCOMPLETE if the lines end before. */
enum sh_parse_result sh_collect_heredocs(struct sh_heredocs *docs,
    const struct sh_tokens *tokens, sh_line_reader read_line, void *context);
enum sh_parse_result sh_attach_heredocs(struct sh_node *node, const struct sh_heredocs *docs);
void sh_heredocs_destroy(struct sh_heredocs *docs);
char *sh_expand_heredoc(struct sh_state *state, const char *source);

/* The delimiter of a here-document: the word without its quotes. The
   caller provides the buffer, which holds strlen(raw) + 1 bytes. */
size_t sh_heredoc_delimiter(const char *raw, char *out);

#endif
