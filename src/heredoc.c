#include "heredoc.h"
#include "quote.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

size_t sh_heredoc_unquote_delimiter(const char *raw, char *out)
{
    size_t len = 0;
    char quote = '\0';

    while (*raw) {
        if (quote && *raw == quote) {
            quote = '\0';
            raw++;
        } else if (!quote && *raw == '$' && raw[1] == '\'') {
            raw += 2;
            while (sh_dollar_quote_next(&raw, &out[len]))
                len++;
            raw += *raw != '\0';
        } else if (!quote && (*raw == '\'' || *raw == '"')) {
            quote = *raw++;
        } else {
            if (*raw == '\\' && raw[1] && (quote == '\0'
                || (quote == '"' && strchr("$`\"\\\n", raw[1]))))
                raw++;
            out[len++] = *raw++;
        }
    }
    out[len] = '\0';
    return len;
}

struct heredoc_buffer {
    char *text;
    size_t used;
    size_t capacity;
};

static bool append_to_buffer(struct heredoc_buffer *buffer, const char *line, size_t length)
{
    size_t wanted;
    char *data;

    if (length >= SIZE_MAX - buffer->used)
        return false;
    wanted = buffer->used + length + 1;
    if (wanted > buffer->capacity) {
        size_t capacity = wanted <= SIZE_MAX / 2 ? wanted * 2 : wanted;

        data = realloc(buffer->text, capacity);
        if (!data)
            return false;
        buffer->text = data;
        buffer->capacity = capacity;
    }
    memcpy(buffer->text + buffer->used, line, length);
    buffer->used += length;
    buffer->text[buffer->used] = '\0';
    return true;
}

static bool ends_with_continuation(const char *line, size_t length)
{
    size_t slashes = 0;

    if (!length || line[--length] != '\n')
        return false;
    while (length && line[length - 1] == '\\') {
        slashes++;
        length--;
    }
    return slashes % 2 != 0;
}

static void remove_leading_tabs(char *line, size_t *length)
{
    size_t offset = 0;

    while (offset < *length && line[offset] == '\t')
        offset++;
    if (offset) {
        memmove(line, line + offset, *length - offset);
        *length -= offset;
    }
}

static enum sh_parse_result read_heredoc_body(struct sh_pending_heredoc *doc, const char *word,
                                              sh_line_reader read_line, void *context)
{
    char *end = malloc(strlen(word) + 1);
    size_t end_length;
    char *line = NULL;
    size_t capacity = 0;
    struct heredoc_buffer body = {0};
    struct heredoc_buffer logical = {0};
    enum sh_parse_result result = SH_PARSE_INCOMPLETE;

    if (!end)
        return SH_PARSE_NOMEM;
    sh_heredoc_unquote_delimiter(word, end);
    doc->expand = strpbrk(word, "'\"\\") == NULL;
    end_length = strlen(end);
    while (1) {
        ssize_t got;
        size_t length;
        bool join;

        got = read_line(&line, &capacity, context);
        if (got < 0)
            break;
        length = (size_t)got;
        join = doc->expand && ends_with_continuation(line, length);
        if (join)
            length -= 2;
        if (!append_to_buffer(&logical, line, length)) {
            result = SH_PARSE_NOMEM;
            break;
        }
        if (join)
            continue;
        if (doc->strip)
            remove_leading_tabs(logical.text, &logical.used);
        length = logical.used;
        if (length && logical.text[length - 1] == '\n')
            length--;
        if (end_length == length && memcmp(logical.text, end, length) == 0) {
            result = SH_PARSE_OK;
            if (!body.text && !append_to_buffer(&body, "", 0))
                result = SH_PARSE_NOMEM;
            break;
        }
        if (!append_to_buffer(&body, logical.text, logical.used)) {
            result = SH_PARSE_NOMEM;
            break;
        }
        logical.used = 0;
    }
    free(logical.text);
    free(line);
    free(end);
    if (result == SH_PARSE_OK)
        doc->body = body.text;
    else
        free(body.text);
    return result;
}

enum sh_parse_result sh_collect_heredocs(struct sh_heredocs *docs,
    const struct sh_tokens *tokens, sh_line_reader read_line, void *context)
{
    size_t ordinal = 0;

    for (size_t i = 0; i + 1 < tokens->count; i++) {
        struct sh_pending_heredoc *doc;
        enum sh_parse_result result;

        if ((tokens->items[i].kind != SH_HEREDOC
                && tokens->items[i].kind != SH_HEREDOC_STRIP)
            || tokens->items[i + 1].kind != SH_WORD)
            continue;
        if (ordinal++ < docs->count)
            continue;
        doc = calloc(1, sizeof(*doc));
        if (!doc)
            return SH_PARSE_NOMEM;
        doc->strip = tokens->items[i].kind == SH_HEREDOC_STRIP;
        result = read_heredoc_body(doc, tokens->items[i + 1].text, read_line, context);
        if (result != SH_PARSE_OK) {
            free(doc);
            return result;
        }
        if (docs->tail)
            docs->tail->next = doc;
        else
            docs->head = doc;
        docs->tail = doc;
        docs->count++;
    }
    return SH_PARSE_OK;
}

enum sh_parse_result sh_attach_heredocs(struct sh_node *node, const struct sh_heredocs *docs)
{
    struct sh_pending_heredoc *doc = docs->head;
    struct sh_node **stack = NULL;
    size_t count = 0;
    size_t capacity = 0;
    enum sh_parse_result result = SH_PARSE_OK;

    if (!doc)
        return SH_PARSE_OK;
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
        for (struct sh_redir *redir = node->redirs; redir; redir = redir->next) {
            if (redir->kind != SH_HEREDOC)
                continue;
            if (!doc) {
                result = SH_PARSE_SYNTAX;
                break;
            }
            redir->heredoc = doc->body;
            redir->heredoc_expand = doc->expand;
            redir->heredoc_strip = doc->strip;
            doc->body = NULL;
            doc = doc->next;
        }
        node = node->right;
    }
    free(stack);
    return result == SH_PARSE_OK && doc ? SH_PARSE_SYNTAX : result;
}

void sh_heredocs_destroy(struct sh_heredocs *docs)
{
    while (docs->head) {
        struct sh_pending_heredoc *doc = docs->head;

        docs->head = doc->next;
        free(doc->body);
        free(doc);
    }
    *docs = (struct sh_heredocs){0};
}
