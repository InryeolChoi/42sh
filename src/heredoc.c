#include "heredoc.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static char *delimiter(const char *raw)
{
    char *text = malloc(strlen(raw) + 1);
    size_t len = 0;
    char quote = '\0';

    if (!text)
        return NULL;
    while (*raw) {
        if (quote && *raw == quote) {
            quote = '\0';
            raw++;
        } else if (!quote && (*raw == '\'' || *raw == '"')) {
            quote = *raw++;
        } else {
            if (*raw == '\\' && raw[1] && (quote == '\0'
                || (quote == '"' && strchr("$`\"\\\n", raw[1]))))
                raw++;
            text[len++] = *raw++;
        }
    }
    text[len] = '\0';
    return text;
}

static bool extend(char **body, size_t *used, const char *line, size_t length)
{
    char *data;

    if (length >= SIZE_MAX - *used)
        return false;
    data = realloc(*body, *used + length + 1);
    if (!data)
        return false;
    memcpy(data + *used, line, length);
    *used += length;
    data[*used] = '\0';
    *body = data;
    return true;
}

static enum sh_parse_result read_body(struct sh_redir *redir, FILE *source, bool interactive)
{
    char *end = delimiter(redir->word);
    char *line = NULL;
    char *body = NULL;
    size_t capacity = 0;
    size_t used = 0;
    enum sh_parse_result result = SH_PARSE_INCOMPLETE;

    if (!end)
        return SH_PARSE_NOMEM;
    while (1) {
        ssize_t got;
        size_t content;

        if (interactive) {
            fputs("> ", stderr);
            fflush(stderr);
        }
        got = getline(&line, &capacity, source);
        if (got < 0)
            break;
        content = (size_t)got;
        if (content && line[content - 1] == '\n')
            content--;
        if (strlen(end) == content && memcmp(line, end, content) == 0) {
            if (!body && !extend(&body, &used, "", 0))
                result = SH_PARSE_NOMEM;
            else
                result = SH_PARSE_OK;
            break;
        }
        if (!extend(&body, &used, line, (size_t)got)) {
            result = SH_PARSE_NOMEM;
            break;
        }
    }
    free(line);
    free(end);
    if (result == SH_PARSE_OK) {
        redir->heredoc = body;
        redir->heredoc_expand = strpbrk(redir->word, "'\"\\") == NULL;
    } else
        free(body);
    return result;
}

enum sh_parse_result sh_read_heredocs(struct sh_node *node, FILE *source, bool interactive)
{
    struct sh_node **stack = NULL;
    size_t count = 0;
    size_t capacity = 0;
    enum sh_parse_result result = SH_PARSE_OK;

    while ((node || count) && result == SH_PARSE_OK) {
        if (node) {
            if (count == capacity) {
                size_t next = capacity ? capacity * 2 : 16;
                struct sh_node **grown = NULL;

                if (next > capacity && next <= SIZE_MAX / sizeof(*stack))
                    grown = realloc(stack, next * sizeof(*stack));
                if (!grown) {
                    result = SH_PARSE_NOMEM;
                    break;
                }
                stack = grown;
                capacity = next;
            }
            stack[count++] = node;
            node = node->left;
            continue;
        }
        node = stack[--count];
        for (struct sh_redir *redir = node->redirs; redir && result == SH_PARSE_OK;
             redir = redir->next) {
            if (redir->kind == SH_HEREDOC)
                result = read_body(redir, source, interactive);
        }
        node = node->right;
    }
    free(stack);
    return result;
}
