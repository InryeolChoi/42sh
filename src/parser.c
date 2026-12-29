#include "shell.h"

#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/*
 *   program  : NEWLINE* [and_or (separator and_or)* [separator]] END
 *   separator: (';' | '&' | NEWLINE) NEWLINE*
 *   and_or   : pipeline (('&&' | '||') NEWLINE* pipeline)*
 *   pipeline : command ('|' NEWLINE* command)*
 *   command  : (WORD | [fd] redirection WORD)+
 *
 * All binary nodes associate to the left. SH_ASYNC holds the whole and_or it
 * puts in the background as left; its right is always null.
 */
struct parser {
    const struct sh_token *items;
    size_t count;
    size_t pos;
    size_t error;
    unsigned nesting;
};

static enum sh_token_kind parse_kind(const struct parser *ps, size_t index)
{
    return index < ps->count ? ps->items[index].kind : SH_END;
}

static enum sh_parse_result parse_fail(struct parser *ps,
    enum sh_parse_result result)
{
    if (ps->pos < ps->count)
        ps->error = ps->items[ps->pos].begin;
    else
        ps->error = ps->count ? ps->items[ps->count - 1].end : 0;
    return result;
}

static void parse_skip_newlines(struct parser *ps)
{
    while (parse_kind(ps, ps->pos) == SH_NEWLINE)
        ps->pos++;
}

static bool parse_is_redir(enum sh_token_kind kind)
{
    return kind == SH_IN || kind == SH_OUT || kind == SH_APPEND
        || kind == SH_HEREDOC || kind == SH_HEREDOC_STRIP
        || kind == SH_DUP_IN || kind == SH_DUP_OUT;
}

/*
 * Is the token at index a descriptor number for the operator touching it?
 * Digits too large for an int are left as an ordinary word.
 */
static bool parse_io_number(const struct parser *ps, size_t index, int *fd)
{
    const struct sh_token *token;
    int value = 0;

    if (parse_kind(ps, index) != SH_WORD
        || !parse_is_redir(parse_kind(ps, index + 1)))
        return false;
    token = &ps->items[index];
    if (token->end != token[1].begin || token->text[0] == '\0')
        return false;
    for (const char *p = token->text; *p; p++) {
        if (*p < '0' || *p > '9' || value > (INT_MAX - (*p - '0')) / 10)
            return false;
        value = value * 10 + (*p - '0');
    }
    *fd = value;
    return true;
}

static char *parse_copy(const char *text)
{
    size_t size = strlen(text) + 1;
    char *copy = malloc(size);

    return copy ? memcpy(copy, text, size) : NULL;
}

/* Take ownership of both children, releasing them when allocation fails. */
static struct sh_node *parse_join(enum sh_node_kind kind, struct sh_node *left,
    struct sh_node *right)
{
    struct sh_node *node = calloc(1, sizeof *node);

    if (!node) {
        sh_node_free(left);
        sh_node_free(right);
        return NULL;
    }
    node->kind = kind;
    node->left = left;
    node->right = right;
    if (left) {
        node->begin = left->begin;
        node->end = left->end;
    }
    if (right) {
        node->begin = left ? node->begin : right->begin;
        node->end = right->end;
    }
    return node;
}

static enum sh_parse_result parse_redir(struct parser *ps,
    struct sh_redir ***tail)
{
    struct sh_redir *redir;
    enum sh_token_kind kind;
    int fd = -1;
    int unused;

    if (parse_io_number(ps, ps->pos, &fd))
        ps->pos++;
    kind = parse_kind(ps, ps->pos++);
    if (fd < 0)
        fd = kind == SH_OUT || kind == SH_APPEND || kind == SH_DUP_OUT;
    /*
     * A newline cannot supply the operand, so end of input is an error too.
     * In "2>&1>f" the 1 is the operand, but in "2>3>f" the 3 is a descriptor.
     */
    if (parse_kind(ps, ps->pos) != SH_WORD
        || (kind != SH_DUP_IN && kind != SH_DUP_OUT
            && parse_io_number(ps, ps->pos, &unused)))
        return parse_fail(ps, SH_PARSE_SYNTAX);
    redir = calloc(1, sizeof *redir);
    if (!redir)
        return parse_fail(ps, SH_PARSE_NOMEM);
    **tail = redir;
    *tail = &redir->next;
    redir->kind = kind == SH_HEREDOC_STRIP ? SH_HEREDOC : kind;
    redir->fd = fd;
    redir->heredoc_strip = kind == SH_HEREDOC_STRIP;
    redir->word = parse_copy(ps->items[ps->pos].text);
    if (!redir->word)
        return parse_fail(ps, SH_PARSE_NOMEM);
    ps->pos++;
    return SH_PARSE_OK;
}

/* Fill node, which stays valid to free after any failure. */
static enum sh_parse_result parse_command_into(struct parser *ps,
    struct sh_node *node)
{
    struct sh_redir **tail = &node->redirs;
    size_t end = ps->pos;
    int unused;

    node->begin = ps->items[ps->pos].begin;
    while (parse_kind(ps, end) == SH_WORD || parse_is_redir(parse_kind(ps, end)))
        end++;
    /* Upper bound on the words, plus a null terminator. */
    node->words = calloc(end - ps->pos + 1, sizeof *node->words);
    if (!node->words)
        return parse_fail(ps, SH_PARSE_NOMEM);
    while (ps->pos < end) {
        if (parse_is_redir(parse_kind(ps, ps->pos))
            || parse_io_number(ps, ps->pos, &unused)) {
            enum sh_parse_result result = parse_redir(ps, &tail);

            if (result != SH_PARSE_OK)
                return result;
            continue;
        }
        node->words[node->word_count] = parse_copy(ps->items[ps->pos].text);
        if (!node->words[node->word_count])
            return parse_fail(ps, SH_PARSE_NOMEM);
        node->word_count++;
        ps->pos++;
    }
    node->end = ps->items[ps->pos - 1].end;
    return SH_PARSE_OK;
}

static enum sh_parse_result parse_program(struct parser *ps, struct sh_node **root,
                                          enum sh_node_kind group);

static bool brace_at(const struct parser *ps, char brace)
{
    const char *text;

    if (parse_kind(ps, ps->pos) != SH_WORD)
        return false;
    text = ps->items[ps->pos].text;
    return text[0] == brace && text[1] == '\0';
}

static bool closes_group(const struct parser *ps, enum sh_node_kind group)
{
    return (group == SH_SUBSHELL && parse_kind(ps, ps->pos) == SH_CLOSE)
        || (group == SH_GROUP && brace_at(ps, '}'));
}

/* A "}" needs no separator before it only just after another ")" or "}". */
static bool closes_after_group(const struct parser *ps, enum sh_node_kind group)
{
    const struct sh_token *before = &ps->items[ps->pos - 1];

    return group == SH_GROUP && brace_at(ps, '}')
        && (before->kind == SH_CLOSE
            || (before->kind == SH_WORD && strcmp(before->text, "}") == 0));
}

static enum sh_parse_result parse_group(struct parser *ps, struct sh_node **out,
                                        enum sh_node_kind group)
{
    struct sh_node *body = NULL;
    struct sh_node *node;
    struct sh_redir **tail;
    enum sh_parse_result result;
    size_t opening = ps->items[ps->pos].begin;
    size_t closing;
    int unused;

    if (ps->nesting >= 128)
        return parse_fail(ps, SH_PARSE_SYNTAX);
    ps->pos++;
    ps->nesting++;
    result = parse_program(ps, &body, group);
    ps->nesting--;
    if (result == SH_PARSE_OK && !closes_group(ps, group))
        result = parse_fail(ps, parse_kind(ps, ps->pos) == SH_END ? SH_PARSE_INCOMPLETE
                                                                 : SH_PARSE_SYNTAX);
    if (result == SH_PARSE_OK && !body)
        result = parse_fail(ps, SH_PARSE_SYNTAX);
    if (result != SH_PARSE_OK) {
        sh_node_free(body);
        return result;
    }
    closing = ps->items[ps->pos].end;
    ps->pos++;
    node = parse_join(group, body, NULL);
    if (!node)
        return parse_fail(ps, SH_PARSE_NOMEM);
    tail = &node->redirs;
    while (result == SH_PARSE_OK && (parse_is_redir(parse_kind(ps, ps->pos))
        || parse_io_number(ps, ps->pos, &unused)))
        result = parse_redir(ps, &tail);
    node->begin = opening;
    node->end = closing;
    if (result == SH_PARSE_OK && ps->pos > 0)
        node->end = ps->items[ps->pos - 1].end;
    if (result != SH_PARSE_OK) {
        sh_node_free(node);
        return result;
    }
    *out = node;
    return SH_PARSE_OK;
}

static enum sh_parse_result parse_command(struct parser *ps,
    struct sh_node **out)
{
    enum sh_token_kind kind = parse_kind(ps, ps->pos);
    enum sh_parse_result result;
    struct sh_node *node;

    if (kind == SH_END)
        return parse_fail(ps, SH_PARSE_INCOMPLETE);
    if (kind == SH_OPEN)
        return parse_group(ps, out, SH_SUBSHELL);
    if (brace_at(ps, '{'))
        return parse_group(ps, out, SH_GROUP);
    if (brace_at(ps, '}'))
        return parse_fail(ps, SH_PARSE_SYNTAX);
    if (kind != SH_WORD && !parse_is_redir(kind))
        return parse_fail(ps, SH_PARSE_SYNTAX);
    node = parse_join(SH_COMMAND, NULL, NULL);
    if (!node)
        return parse_fail(ps, SH_PARSE_NOMEM);
    result = parse_command_into(ps, node);
    if (result != SH_PARSE_OK) {
        sh_node_free(node);
        return result;
    }
    *out = node;
    return SH_PARSE_OK;
}

/* Join *left with right, or release both and clear *left. */
static enum sh_parse_result parse_extend(struct parser *ps,
    enum sh_node_kind kind, struct sh_node **left, struct sh_node *right)
{
    *left = parse_join(kind, *left, right);
    return *left ? SH_PARSE_OK : parse_fail(ps, SH_PARSE_NOMEM);
}

static enum sh_parse_result parse_pipeline(struct parser *ps,
    struct sh_node **out)
{
    struct sh_node *left = NULL;
    enum sh_parse_result result = parse_command(ps, &left);

    while (result == SH_PARSE_OK && parse_kind(ps, ps->pos) == SH_PIPE) {
        struct sh_node *right = NULL;

        ps->pos++;
        parse_skip_newlines(ps);
        result = parse_command(ps, &right);
        if (result == SH_PARSE_OK)
            result = parse_extend(ps, SH_PIPELINE, &left, right);
    }
    if (result != SH_PARSE_OK) {
        sh_node_free(left);
        return result;
    }
    *out = left;
    return SH_PARSE_OK;
}

static enum sh_parse_result parse_and_or(struct parser *ps,
    struct sh_node **out)
{
    struct sh_node *left = NULL;
    enum sh_parse_result result = parse_pipeline(ps, &left);

    while (result == SH_PARSE_OK) {
        enum sh_token_kind kind = parse_kind(ps, ps->pos);
        struct sh_node *right = NULL;

        if (kind != SH_AND && kind != SH_OR)
            break;
        ps->pos++;
        parse_skip_newlines(ps);
        result = parse_pipeline(ps, &right);
        if (result == SH_PARSE_OK)
            result = parse_extend(ps, kind == SH_AND ? SH_IF_AND : SH_IF_OR,
                &left, right);
    }
    if (result != SH_PARSE_OK) {
        sh_node_free(left);
        return result;
    }
    *out = left;
    return SH_PARSE_OK;
}

static enum sh_parse_result parse_program(struct parser *ps, struct sh_node **root,
                                          enum sh_node_kind group)
{
    parse_skip_newlines(ps);
    while (parse_kind(ps, ps->pos) != SH_END && !closes_group(ps, group)) {
        struct sh_node *item = NULL;
        enum sh_parse_result result = parse_and_or(ps, &item);
        enum sh_token_kind separator;

        if (result != SH_PARSE_OK)
            return result;
        /* parse_and_or stops only at a separator or the end. */
        separator = parse_kind(ps, ps->pos);
        if (separator != SH_AMP && separator != SH_SEMI && separator != SH_NEWLINE
            && separator != SH_END && !(group == SH_SUBSHELL && separator == SH_CLOSE)
            && !closes_after_group(ps, group)) {
            sh_node_free(item);
            return parse_fail(ps, SH_PARSE_SYNTAX);
        }
        if (separator == SH_AMP) {
            size_t separator_end = ps->items[ps->pos].end;

            result = parse_extend(ps, SH_ASYNC, &item, NULL);
            if (result == SH_PARSE_OK)
                item->end = separator_end;
        }
        if (result == SH_PARSE_OK && *root)
            result = parse_extend(ps, SH_SEQUENCE, root, item);
        else if (result == SH_PARSE_OK)
            *root = item;
        if (result != SH_PARSE_OK)
            return result;
        if (separator == SH_CLOSE || closes_after_group(ps, group))
            break;
        if (separator != SH_END)
            ps->pos++;
        parse_skip_newlines(ps);
    }
    return SH_PARSE_OK;
}

enum sh_parse_result sh_parse(const struct sh_tokens *tokens,
    struct sh_node **out, size_t *error)
{
    struct parser ps = {.items = tokens->items, .count = tokens->count};
    struct sh_node *root = NULL;
    enum sh_parse_result result = parse_program(&ps, &root, SH_COMMAND);

    if (result != SH_PARSE_OK) {
        sh_node_free(root);
        root = NULL;
        if (error)
            *error = ps.error;
    }
    *out = root;
    return result;
}

static void parse_free_command(struct sh_node *node)
{
    struct sh_redir *redir = node->redirs;

    for (size_t i = 0; i < node->word_count; i++)
        free(node->words[i]);
    free(node->words);
    while (redir) {
        struct sh_redir *next = redir->next;

        free(redir->word);
        free(redir->heredoc);
        free(redir);
        redir = next;
    }
}

/* Rotate left children up instead of recursing: long lists make deep trees. */
void sh_node_free(struct sh_node *node)
{
    while (node) {
        struct sh_node *next = node->left;

        if (next) {
            node->left = next->right;
            next->right = node;
        } else {
            next = node->right;
            parse_free_command(node);
            free(node);
        }
        node = next;
    }
}
