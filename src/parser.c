#include "shell.h"

#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

struct parser {
    const struct sh_token *items;
    size_t count;
    size_t pos;
    size_t error;
    unsigned nesting;
};

static enum sh_token_kind token_kind_at(const struct parser *parser, size_t index)
{
    return index < parser->count ? parser->items[index].kind : SH_END;
}

static enum sh_parse_result stop_parsing(struct parser *parser,
    enum sh_parse_result result)
{
    if (parser->pos < parser->count)
        parser->error = parser->items[parser->pos].begin;
    else
        parser->error = parser->count ? parser->items[parser->count - 1].end : 0;
    return result;
}

static void skip_newlines(struct parser *parser)
{
    while (token_kind_at(parser, parser->pos) == SH_NEWLINE)
        parser->pos++;
}

static bool is_redirection_operator(enum sh_token_kind kind)
{
    return kind == SH_IN || kind == SH_OUT || kind == SH_APPEND
        || kind == SH_HEREDOC || kind == SH_HEREDOC_STRIP
        || kind == SH_DUP_IN || kind == SH_DUP_OUT
        || kind == SH_CLOBBER || kind == SH_READ_WRITE;
}

static bool is_descriptor_number(const struct parser *parser, size_t index, int *fd)
{
    const struct sh_token *token;
    int value = 0;

    if (token_kind_at(parser, index) != SH_WORD
        || !is_redirection_operator(token_kind_at(parser, index + 1)))
        return false;
    token = &parser->items[index];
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

static char *copy_text(const char *text)
{
    size_t size = strlen(text) + 1;
    char *copy = malloc(size);

    return copy ? memcpy(copy, text, size) : NULL;
}

static struct sh_node *join_nodes(enum sh_node_kind kind, struct sh_node *left,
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

static enum sh_parse_result parse_redir(struct parser *parser,
    struct sh_redir ***tail)
{
    struct sh_redir *redir;
    enum sh_token_kind kind;
    int fd = -1;
    int unused;

    if (is_descriptor_number(parser, parser->pos, &fd))
        parser->pos++;
    kind = token_kind_at(parser, parser->pos++);
    if (fd < 0)
        fd = kind == SH_OUT || kind == SH_APPEND || kind == SH_DUP_OUT
            || kind == SH_CLOBBER;
    if (token_kind_at(parser, parser->pos) != SH_WORD
        || (kind != SH_DUP_IN && kind != SH_DUP_OUT
            && is_descriptor_number(parser, parser->pos, &unused)))
        return stop_parsing(parser, SH_PARSE_SYNTAX);
    redir = calloc(1, sizeof *redir);
    if (!redir)
        return stop_parsing(parser, SH_PARSE_NOMEM);
    **tail = redir;
    *tail = &redir->next;
    redir->kind = kind;
    redir->fd = fd;
    if (kind == SH_HEREDOC_STRIP) {
        redir->kind = SH_HEREDOC;
        redir->heredoc_strip = true;
    }
    redir->word = copy_text(parser->items[parser->pos].text);
    if (!redir->word)
        return stop_parsing(parser, SH_PARSE_NOMEM);
    parser->pos++;
    return SH_PARSE_OK;
}

static enum sh_parse_result parse_command_into(struct parser *parser,
    struct sh_node *node)
{
    struct sh_redir **tail = &node->redirs;
    size_t end = parser->pos;
    int unused;

    node->begin = parser->items[parser->pos].begin;
    while (token_kind_at(parser, end) == SH_WORD
        || is_redirection_operator(token_kind_at(parser, end)))
        end++;
    node->words = calloc(end - parser->pos + 1, sizeof *node->words);
    if (!node->words)
        return stop_parsing(parser, SH_PARSE_NOMEM);
    while (parser->pos < end) {
        if (is_redirection_operator(token_kind_at(parser, parser->pos))
            || is_descriptor_number(parser, parser->pos, &unused)) {
            enum sh_parse_result result = parse_redir(parser, &tail);

            if (result != SH_PARSE_OK)
                return result;
            continue;
        }
        node->words[node->word_count] = copy_text(parser->items[parser->pos].text);
        if (!node->words[node->word_count])
            return stop_parsing(parser, SH_PARSE_NOMEM);
        node->word_count++;
        parser->pos++;
    }
    node->end = parser->items[parser->pos - 1].end;
    return SH_PARSE_OK;
}

enum closer {
    CLOSE_PAREN = 1, CLOSE_BRACE = 2, CLOSE_THEN = 4, CLOSE_ELSE = 8,
    CLOSE_FI = 16, CLOSE_DO = 32, CLOSE_DONE = 64, CLOSE_ITEM = 128, CLOSE_ESAC = 256
};

static enum sh_parse_result parse_program(struct parser *parser, struct sh_node **root,
                                          unsigned closers);

static bool is_at_word(const struct parser *parser, const char *text)
{
    return token_kind_at(parser, parser->pos) == SH_WORD
        && strcmp(parser->items[parser->pos].text, text) == 0;
}

static unsigned find_closer(const struct parser *parser)
{
    static const struct {
        const char *text;
        unsigned closer;
    } words[] = {
        {"}", CLOSE_BRACE}, {"then", CLOSE_THEN}, {"elif", CLOSE_ELSE},
        {"else", CLOSE_ELSE}, {"fi", CLOSE_FI}, {"do", CLOSE_DO},
        {"done", CLOSE_DONE}, {"esac", CLOSE_ESAC},
    };

    if (token_kind_at(parser, parser->pos) == SH_CLOSE)
        return CLOSE_PAREN;
    if (token_kind_at(parser, parser->pos) == SH_DSEMI
        || token_kind_at(parser, parser->pos) == SH_FALL_THROUGH)
        return CLOSE_ITEM;
    for (size_t i = 0; i < sizeof words / sizeof *words; i++) {
        if (is_at_word(parser, words[i].text))
            return words[i].closer;
    }
    return 0;
}

static bool closes_after_compound(const struct parser *parser, unsigned closers)
{
    static const char *const ends[] = {"}", "fi", "done", "esac"};
    const struct sh_token *before = &parser->items[parser->pos - 1];

    if (token_kind_at(parser, parser->pos) != SH_WORD || !(find_closer(parser) & closers))
        return false;
    if (before->kind == SH_CLOSE)
        return true;
    for (size_t i = 0; before->kind == SH_WORD && i < sizeof ends / sizeof *ends; i++) {
        if (strcmp(before->text, ends[i]) == 0)
            return true;
    }
    return false;
}

static enum sh_parse_result report_unexpected_token(struct parser *parser)
{
    if (token_kind_at(parser, parser->pos) == SH_END)
        return stop_parsing(parser, SH_PARSE_INCOMPLETE);
    return stop_parsing(parser, SH_PARSE_SYNTAX);
}

static enum sh_parse_result expect_word(struct parser *parser, const char *word)
{
    if (!is_at_word(parser, word))
        return report_unexpected_token(parser);
    parser->pos++;
    return SH_PARSE_OK;
}

static enum sh_parse_result create_node(struct parser *parser, enum sh_node_kind kind,
    struct sh_node **out)
{
    *out = join_nodes(kind, NULL, NULL);
    if (!*out)
        return stop_parsing(parser, SH_PARSE_NOMEM);
    return SH_PARSE_OK;
}

static enum sh_parse_result parse_list(struct parser *parser, unsigned closers,
    struct sh_node **out)
{
    enum sh_parse_result result = parse_program(parser, out, closers);

    if (result == SH_PARSE_OK && (!*out || !(find_closer(parser) & closers)))
        result = report_unexpected_token(parser);
    return result;
}

static enum sh_parse_result parse_words(struct parser *parser, struct sh_node *node,
    size_t count)
{
    char **words = realloc(node->words, (node->word_count + count + 1) * sizeof *words);

    if (!words)
        return stop_parsing(parser, SH_PARSE_NOMEM);
    node->words = words;
    words[node->word_count] = NULL;
    while (count-- > 0) {
        char *copy = copy_text(parser->items[parser->pos].text);

        if (!copy)
            return stop_parsing(parser, SH_PARSE_NOMEM);
        words[node->word_count++] = copy;
        words[node->word_count] = NULL;
        parser->pos++;
    }
    return SH_PARSE_OK;
}

static enum sh_parse_result parse_condition_and_list(struct parser *parser, const char *begin,
    unsigned before, unsigned after, struct sh_node **out)
{
    enum sh_parse_result result = create_node(parser, SH_PARTS, out);

    if (result == SH_PARSE_OK)
        result = parse_list(parser, before, &(*out)->left);
    if (result == SH_PARSE_OK)
        result = expect_word(parser, begin);
    if (result != SH_PARSE_OK)
        return result;
    out = &(*out)->right;
    if (after != CLOSE_DONE) {
        result = create_node(parser, SH_PARTS, out);
        if (result != SH_PARSE_OK)
            return result;
        out = &(*out)->left;
    }
    return parse_list(parser, after, out);
}

static enum sh_parse_result parse_if(struct parser *parser, struct sh_node *node)
{
    for (;;) {
        enum sh_parse_result result;
        struct sh_node **otherwise;

        parser->pos++;
        result = parse_condition_and_list(parser, "then", CLOSE_THEN, CLOSE_ELSE | CLOSE_FI,
            &node->left);
        if (result != SH_PARSE_OK)
            return result;
        otherwise = &node->left->right->right;
        if (is_at_word(parser, "elif")) {
            result = create_node(parser, SH_IF, otherwise);
            if (result != SH_PARSE_OK)
                return result;
            node = *otherwise;
            continue;
        }
        if (is_at_word(parser, "else")) {
            parser->pos++;
            result = parse_list(parser, CLOSE_FI, otherwise);
        }
        if (result != SH_PARSE_OK)
        return result;
    return expect_word(parser, "fi");
    }
}

static enum sh_parse_result parse_loop(struct parser *parser, struct sh_node *node)
{
    enum sh_parse_result result;

    parser->pos++;
    result = parse_condition_and_list(parser, "do", CLOSE_DO, CLOSE_DONE, &node->left);
    if (result != SH_PARSE_OK)
        return result;
    return expect_word(parser, "done");
}

static bool is_at_valid_name(const struct parser *parser)
{
    const char *text;

    if (token_kind_at(parser, parser->pos) != SH_WORD)
        return false;
    text = parser->items[parser->pos].text;
    if (*text >= '0' && *text <= '9')
        return false;
    for (; *text; text++) {
        if (!((*text >= 'a' && *text <= 'z') || (*text >= 'A' && *text <= 'Z')
                || (*text >= '0' && *text <= '9') || *text == '_'))
            return false;
    }
    return true;
}

static enum sh_parse_result parse_for(struct parser *parser, struct sh_node *node)
{
    enum sh_parse_result result;
    size_t count = 0;

    parser->pos++;
    if (!is_at_valid_name(parser))
        return report_unexpected_token(parser);
    result = parse_words(parser, node, 1);
    if (result != SH_PARSE_OK)
        return result;
    if (token_kind_at(parser, parser->pos) == SH_SEMI)
        parser->pos++;
    else
        skip_newlines(parser);
    if (is_at_word(parser, "in") && parser->items[parser->pos - 1].kind != SH_SEMI) {
        parser->pos++;
        while (token_kind_at(parser, parser->pos + count) == SH_WORD)
            count++;
        result = parse_words(parser, node, count);
        if (result != SH_PARSE_OK)
            return result;
        if (token_kind_at(parser, parser->pos) != SH_SEMI
            && token_kind_at(parser, parser->pos) != SH_NEWLINE)
            return report_unexpected_token(parser);
        parser->pos++;
    } else {
        static struct sh_token every = {.kind = SH_WORD, .text = "\"$@\""};
        struct parser one = {.items = &every, .count = 1};

        result = parse_words(&one, node, 1);
        if (result != SH_PARSE_OK)
            return stop_parsing(parser, result);
    }
    skip_newlines(parser);
    result = expect_word(parser, "do");
    if (result == SH_PARSE_OK)
        result = parse_list(parser, CLOSE_DONE, &node->left);
    if (result != SH_PARSE_OK)
        return result;
    return expect_word(parser, "done");
}

static enum sh_parse_result parse_case_item(struct parser *parser, struct sh_node *item)
{
    enum sh_parse_result result;

    if (token_kind_at(parser, parser->pos) == SH_OPEN)
        parser->pos++;
    for (;;) {
        if (token_kind_at(parser, parser->pos) != SH_WORD)
            return report_unexpected_token(parser);
        result = parse_words(parser, item, 1);
        if (result != SH_PARSE_OK)
            return result;
        if (token_kind_at(parser, parser->pos) != SH_PIPE)
            break;
        parser->pos++;
    }
    if (token_kind_at(parser, parser->pos) != SH_CLOSE)
        return report_unexpected_token(parser);
    parser->pos++;
    result = parse_program(parser, &item->left, CLOSE_ITEM | CLOSE_ESAC);
    if (result != SH_PARSE_OK)
        return result;
    if (!(find_closer(parser) & (CLOSE_ITEM | CLOSE_ESAC)))
        return report_unexpected_token(parser);
    item->falls_through = token_kind_at(parser, parser->pos) == SH_FALL_THROUGH;
    if (item->falls_through || token_kind_at(parser, parser->pos) == SH_DSEMI)
        parser->pos++;
    skip_newlines(parser);
    return SH_PARSE_OK;
}

static enum sh_parse_result parse_case(struct parser *parser, struct sh_node *node)
{
    struct sh_node **item = &node->left;
    enum sh_parse_result result;

    parser->pos++;
    if (token_kind_at(parser, parser->pos) != SH_WORD)
        return report_unexpected_token(parser);
    result = parse_words(parser, node, 1);
    skip_newlines(parser);
    if (result == SH_PARSE_OK)
        result = expect_word(parser, "in");
    skip_newlines(parser);
    while (result == SH_PARSE_OK && !is_at_word(parser, "esac")) {
        result = create_node(parser, SH_ITEM, item);
        if (result == SH_PARSE_OK)
            result = parse_case_item(parser, *item);
        if (result == SH_PARSE_OK)
            item = &(*item)->right;
    }
    if (result != SH_PARSE_OK)
        return result;
    return expect_word(parser, "esac");
}

static enum sh_node_kind find_compound_kind(const struct parser *parser)
{
    static const struct {
        const char *text;
        enum sh_node_kind kind;
    } words[] = {
        {"{", SH_GROUP}, {"if", SH_IF}, {"while", SH_WHILE}, {"until", SH_UNTIL},
        {"for", SH_FOR}, {"case", SH_CASE},
    };

    if (token_kind_at(parser, parser->pos) == SH_OPEN)
        return SH_SUBSHELL;
    for (size_t i = 0; i < sizeof words / sizeof *words; i++) {
        if (is_at_word(parser, words[i].text))
            return words[i].kind;
    }
    return SH_COMMAND;
}

static enum sh_parse_result parse_compound_into(struct parser *parser,
    struct sh_node *node)
{
    unsigned closer = CLOSE_BRACE;
    enum sh_parse_result result;

    switch (node->kind) {
    case SH_IF:
        return parse_if(parser, node);
    case SH_WHILE:
    case SH_UNTIL:
        return parse_loop(parser, node);
    case SH_FOR:
        return parse_for(parser, node);
    case SH_CASE:
        return parse_case(parser, node);
    default:
        if (node->kind == SH_SUBSHELL)
            closer = CLOSE_PAREN;
        parser->pos++;
        result = parse_list(parser, closer, &node->left);
        parser->pos += result == SH_PARSE_OK;
        return result;
    }
}

static enum sh_parse_result parse_compound(struct parser *parser, struct sh_node **out,
    enum sh_node_kind kind)
{
    struct sh_redir **tail;
    struct sh_node *node;
    enum sh_parse_result result;
    size_t opening = parser->items[parser->pos].begin;
    int unused;

    if (parser->nesting >= 128)
        return stop_parsing(parser, SH_PARSE_SYNTAX);
    result = create_node(parser, kind, &node);
    if (result != SH_PARSE_OK)
        return result;
    parser->nesting++;
    result = parse_compound_into(parser, node);
    parser->nesting--;
    tail = &node->redirs;
    while (result == SH_PARSE_OK && (is_redirection_operator(token_kind_at(parser, parser->pos))
        || is_descriptor_number(parser, parser->pos, &unused)))
        result = parse_redir(parser, &tail);
    if (result != SH_PARSE_OK) {
        sh_node_free(node);
        return result;
    }
    node->begin = opening;
    node->end = parser->items[parser->pos - 1].end;
    *out = node;
    return SH_PARSE_OK;
}

static enum sh_parse_result parse_function(struct parser *parser, struct sh_node **out)
{
    struct sh_node *node;
    enum sh_parse_result result;
    size_t opening = parser->items[parser->pos].begin;

    if (!is_at_valid_name(parser)) {
        parser->pos++;
        return stop_parsing(parser, SH_PARSE_SYNTAX);
    }
    result = create_node(parser, SH_FUNCTION, &node);
    if (result != SH_PARSE_OK)
        return result;
    result = parse_words(parser, node, 1);
    if (result == SH_PARSE_OK) {
        parser->pos++;
        if (token_kind_at(parser, parser->pos) != SH_CLOSE)
            result = report_unexpected_token(parser);
        else
            parser->pos++;
    }
    if (result == SH_PARSE_OK) {
        enum sh_node_kind kind;

        skip_newlines(parser);
        kind = find_compound_kind(parser);
        if (kind == SH_COMMAND)
            result = report_unexpected_token(parser);
        else
            result = parse_compound(parser, &node->left, kind);
    }
    if (result != SH_PARSE_OK) {
        sh_node_free(node);
        return result;
    }
    node->begin = opening;
    node->end = node->left->end;
    *out = node;
    return SH_PARSE_OK;
}

static enum sh_parse_result parse_command(struct parser *parser,
    struct sh_node **out)
{
    enum sh_token_kind kind = token_kind_at(parser, parser->pos);
    enum sh_node_kind compound = find_compound_kind(parser);
    enum sh_parse_result result;
    struct sh_node *node;

    if (kind == SH_END)
        return stop_parsing(parser, SH_PARSE_INCOMPLETE);
    if (compound != SH_COMMAND)
        return parse_compound(parser, out, compound);
    if (find_closer(parser) || is_at_word(parser, "!")
        || (kind != SH_WORD && !is_redirection_operator(kind)))
        return stop_parsing(parser, SH_PARSE_SYNTAX);
    if (kind == SH_WORD && token_kind_at(parser, parser->pos + 1) == SH_OPEN)
        return parse_function(parser, out);
    node = join_nodes(SH_COMMAND, NULL, NULL);
    if (!node)
        return stop_parsing(parser, SH_PARSE_NOMEM);
    result = parse_command_into(parser, node);
    if (result != SH_PARSE_OK) {
        sh_node_free(node);
        return result;
    }
    *out = node;
    return SH_PARSE_OK;
}

static enum sh_parse_result extend_tree(struct parser *parser,
    enum sh_node_kind kind, struct sh_node **left, struct sh_node *right)
{
    *left = join_nodes(kind, *left, right);
    if (!*left)
        return stop_parsing(parser, SH_PARSE_NOMEM);
    return SH_PARSE_OK;
}

static enum sh_parse_result parse_pipeline(struct parser *parser,
    struct sh_node **out)
{
    struct sh_node *left = NULL;
    bool negated = is_at_word(parser, "!");
    size_t begin = parser->pos < parser->count ? parser->items[parser->pos].begin : 0;
    enum sh_parse_result result;

    parser->pos += negated;
    result = parse_command(parser, &left);

    while (result == SH_PARSE_OK && token_kind_at(parser, parser->pos) == SH_PIPE) {
        struct sh_node *right = NULL;

        parser->pos++;
        skip_newlines(parser);
        result = parse_command(parser, &right);
        if (result == SH_PARSE_OK)
            result = extend_tree(parser, SH_PIPELINE, &left, right);
    }
    if (result == SH_PARSE_OK && negated) {
        result = extend_tree(parser, SH_NOT, &left, NULL);
        if (result == SH_PARSE_OK)
            left->begin = begin;
    }
    if (result != SH_PARSE_OK) {
        sh_node_free(left);
        return result;
    }
    *out = left;
    return SH_PARSE_OK;
}

static enum sh_parse_result parse_and_or(struct parser *parser,
    struct sh_node **out)
{
    struct sh_node *left = NULL;
    enum sh_parse_result result = parse_pipeline(parser, &left);

    while (result == SH_PARSE_OK) {
        enum sh_token_kind kind = token_kind_at(parser, parser->pos);
        struct sh_node *right = NULL;

        if (kind != SH_AND && kind != SH_OR)
            break;
        parser->pos++;
        skip_newlines(parser);
        result = parse_pipeline(parser, &right);
        if (result == SH_PARSE_OK && kind == SH_AND)
            result = extend_tree(parser, SH_IF_AND, &left, right);
        else if (result == SH_PARSE_OK)
            result = extend_tree(parser, SH_IF_OR, &left, right);
    }
    if (result != SH_PARSE_OK) {
        sh_node_free(left);
        return result;
    }
    *out = left;
    return SH_PARSE_OK;
}

static enum sh_parse_result parse_program(struct parser *parser, struct sh_node **root,
                                          unsigned closers)
{
    skip_newlines(parser);
    while (token_kind_at(parser, parser->pos) != SH_END && !(find_closer(parser) & closers)) {
        struct sh_node *item = NULL;
        enum sh_parse_result result = parse_and_or(parser, &item);
        enum sh_token_kind separator;
        bool closed;

        if (result != SH_PARSE_OK)
            return result;
        separator = token_kind_at(parser, parser->pos);
        closed = (separator != SH_WORD && (find_closer(parser) & closers))
            || closes_after_compound(parser, closers);
        if (separator != SH_AMP && separator != SH_SEMI && separator != SH_NEWLINE
            && separator != SH_END && !closed) {
            sh_node_free(item);
            return stop_parsing(parser, SH_PARSE_SYNTAX);
        }
        if (separator == SH_AMP) {
            size_t separator_end = parser->items[parser->pos].end;

            result = extend_tree(parser, SH_ASYNC, &item, NULL);
            if (result == SH_PARSE_OK)
                item->end = separator_end;
        }
        if (result == SH_PARSE_OK && *root)
            result = extend_tree(parser, SH_SEQUENCE, root, item);
        else if (result == SH_PARSE_OK)
            *root = item;
        if (result != SH_PARSE_OK)
            return result;
        if (closed)
            break;
        if (separator != SH_END)
            parser->pos++;
        skip_newlines(parser);
    }
    return SH_PARSE_OK;
}

enum sh_parse_result sh_parse(const struct sh_tokens *tokens,
    struct sh_node **out, size_t *error)
{
    struct parser parser = {.items = tokens->items, .count = tokens->count};
    struct sh_node *root = NULL;
    enum sh_parse_result result = parse_program(&parser, &root, 0);

    if (result != SH_PARSE_OK) {
        sh_node_free(root);
        root = NULL;
        if (error)
            *error = parser.error;
    }
    *out = root;
    return result;
}

static void free_command(struct sh_node *node)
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

void sh_node_free(struct sh_node *node)
{
    if (node && node->references > 0) {
        node->references--;
        return;
    }
    while (node) {
        struct sh_node *next = node->left;

        if (node->kind == SH_FUNCTION && next) {
            node->left = NULL;
            sh_node_free(next);
            next = NULL;
        }

        if (next) {
            node->left = next->right;
            next->right = node;
        } else {
            next = node->right;
            free_command(node);
            free(node);
        }
        node = next;
    }
}
