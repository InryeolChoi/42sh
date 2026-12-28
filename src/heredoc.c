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
    if (result == SH_PARSE_OK)
        redir->heredoc = body;
    else
        free(body);
    return result;
}

enum sh_parse_result sh_read_heredocs(struct sh_node *node, FILE *source, bool interactive)
{
    enum sh_parse_result result;
    struct sh_redir *redir;

    if (!node)
        return SH_PARSE_OK;
    result = sh_read_heredocs(node->left, source, interactive);
    if (result != SH_PARSE_OK)
        return result;
    for (redir = node->redirs; redir; redir = redir->next) {
        if (redir->kind != SH_HEREDOC)
            continue;
        result = read_body(redir, source, interactive);
        if (result != SH_PARSE_OK)
            return result;
    }
    return sh_read_heredocs(node->right, source, interactive);
}
