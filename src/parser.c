#include "shell.h"

#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/*
 *   program  : NEWLINE* [and_or (separator and_or)* [separator]] END
 *   separator: (';' | '&' | NEWLINE) NEWLINE*
 *   and_or   : pipeline (('&&' | '||') NEWLINE* pipeline)*
 *   pipeline : ['!'] command ('|' NEWLINE* command)*
 *   command  : (WORD | [fd] redirection WORD)+ | NAME '(' ')' NEWLINE* compound
 *            | compound
 *   compound : (group | if | while | until | for | case) ([fd] redirection WORD)*
 *
 * A program inside a compound must not be empty and ends at the word or operator
 * that closes it.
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
        || kind == SH_DUP_IN || kind == SH_DUP_OUT
        || kind == SH_CLOBBER || kind == SH_READ_WRITE;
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
        fd = kind == SH_OUT || kind == SH_APPEND || kind == SH_DUP_OUT
            || kind == SH_CLOBBER;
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

/* What may end a list, to be combined. */
enum closer {
    CLOSE_PAREN = 1, CLOSE_BRACE = 2, CLOSE_THEN = 4, CLOSE_ELSE = 8,
    CLOSE_FI = 16, CLOSE_DO = 32, CLOSE_DONE = 64, CLOSE_ITEM = 128, CLOSE_ESAC = 256
};

static enum sh_parse_result parse_program(struct parser *ps, struct sh_node **root,
                                          unsigned closers);

/* Quotes are still in the text, so a quoted word is never a reserved one. */
static bool word_at(const struct parser *ps, const char *text)
{
    return parse_kind(ps, ps->pos) == SH_WORD
        && strcmp(ps->items[ps->pos].text, text) == 0;
}

/* The closer at the current place, or 0. */
static unsigned closer_at(const struct parser *ps)
{
    static const struct {
        const char *text;
        unsigned closer;
    } words[] = {
        {"}", CLOSE_BRACE}, {"then", CLOSE_THEN}, {"elif", CLOSE_ELSE},
        {"else", CLOSE_ELSE}, {"fi", CLOSE_FI}, {"do", CLOSE_DO},
        {"done", CLOSE_DONE}, {"esac", CLOSE_ESAC},
    };

    if (parse_kind(ps, ps->pos) == SH_CLOSE)
        return CLOSE_PAREN;
    if (parse_kind(ps, ps->pos) == SH_DSEMI || parse_kind(ps, ps->pos) == SH_FALL_THROUGH)
        return CLOSE_ITEM;
    for (size_t i = 0; i < sizeof words / sizeof *words; i++) {
        if (word_at(ps, words[i].text))
            return words[i].closer;
    }
    return 0;
}

/* A closing word needs no separator before it only just after another one. */
static bool closes_after_compound(const struct parser *ps, unsigned closers)
{
    static const char *const ends[] = {"}", "fi", "done", "esac"};
    const struct sh_token *before = &ps->items[ps->pos - 1];

    if (parse_kind(ps, ps->pos) != SH_WORD || !(closer_at(ps) & closers))
        return false;
    if (before->kind == SH_CLOSE)
        return true;
    for (size_t i = 0; before->kind == SH_WORD && i < sizeof ends / sizeof *ends; i++) {
        if (strcmp(before->text, ends[i]) == 0)
            return true;
    }
    return false;
}

/* The input ends too early, or has something else than what must come here. */
static enum sh_parse_result parse_unexpected(struct parser *ps)
{
    return parse_fail(ps, parse_kind(ps, ps->pos) == SH_END ? SH_PARSE_INCOMPLETE
                                                            : SH_PARSE_SYNTAX);
}

static enum sh_parse_result parse_expect(struct parser *ps, const char *word)
{
    if (!word_at(ps, word))
        return parse_unexpected(ps);
    ps->pos++;
    return SH_PARSE_OK;
}

/* Store an empty node where it belongs, so that it is freed with the rest. */
static enum sh_parse_result parse_node(struct parser *ps, enum sh_node_kind kind,
    struct sh_node **out)
{
    *out = parse_join(kind, NULL, NULL);
    return *out ? SH_PARSE_OK : parse_fail(ps, SH_PARSE_NOMEM);
}

/* A list that must not be empty, up to one of the closers. */
static enum sh_parse_result parse_list(struct parser *ps, unsigned closers,
    struct sh_node **out)
{
    enum sh_parse_result result = parse_program(ps, out, closers);

    if (result == SH_PARSE_OK && (!*out || !(closer_at(ps) & closers)))
        result = parse_unexpected(ps);
    return result;
}

/* Take the words from the current place on, after the first ones in node. */
static enum sh_parse_result parse_words(struct parser *ps, struct sh_node *node,
    size_t count)
{
    char **words = realloc(node->words, (node->word_count + count + 1) * sizeof *words);

    if (!words)
        return parse_fail(ps, SH_PARSE_NOMEM);
    node->words = words;
    words[node->word_count] = NULL;
    while (count-- > 0) {
        char *copy = parse_copy(ps->items[ps->pos].text);

        if (!copy)
            return parse_fail(ps, SH_PARSE_NOMEM);
        words[node->word_count++] = copy;
        words[node->word_count] = NULL;
        ps->pos++;
    }
    return SH_PARSE_OK;
}

/* A condition and the list it guards, after the word that begins them. */
static enum sh_parse_result parse_guarded(struct parser *ps, const char *begin,
    unsigned before, unsigned after, struct sh_node **out)
{
    enum sh_parse_result result = parse_node(ps, SH_PARTS, out);

    if (result == SH_PARSE_OK)
        result = parse_list(ps, before, &(*out)->left);
    if (result == SH_PARSE_OK)
        result = parse_expect(ps, begin);
    if (result != SH_PARSE_OK)
        return result;
    out = &(*out)->right;
    if (after != CLOSE_DONE) {
        /* That of an if has room for what comes otherwise. */
        result = parse_node(ps, SH_PARTS, out);
        if (result != SH_PARSE_OK)
            return result;
        out = &(*out)->left;
    }
    return parse_list(ps, after, out);
}

static enum sh_parse_result parse_if(struct parser *ps, struct sh_node *node)
{
    for (;;) {
        enum sh_parse_result result;
        struct sh_node **otherwise;

        ps->pos++;
        result = parse_guarded(ps, "then", CLOSE_THEN, CLOSE_ELSE | CLOSE_FI, &node->left);
        if (result != SH_PARSE_OK)
            return result;
        otherwise = &node->left->right->right;
        if (word_at(ps, "elif")) {
            result = parse_node(ps, SH_IF, otherwise);
            if (result != SH_PARSE_OK)
                return result;
            node = *otherwise;
            continue;
        }
        if (word_at(ps, "else")) {
            ps->pos++;
            result = parse_list(ps, CLOSE_FI, otherwise);
        }
        return result == SH_PARSE_OK ? parse_expect(ps, "fi") : result;
    }
}

static enum sh_parse_result parse_loop(struct parser *ps, struct sh_node *node)
{
    enum sh_parse_result result;

    ps->pos++;
    result = parse_guarded(ps, "do", CLOSE_DO, CLOSE_DONE, &node->left);
    return result == SH_PARSE_OK ? parse_expect(ps, "done") : result;
}

static bool valid_name_at(const struct parser *ps)
{
    const char *text;

    if (parse_kind(ps, ps->pos) != SH_WORD)
        return false;
    text = ps->items[ps->pos].text;
    if (*text >= '0' && *text <= '9')
        return false;
    for (; *text; text++) {
        if (!((*text >= 'a' && *text <= 'z') || (*text >= 'A' && *text <= 'Z')
                || (*text >= '0' && *text <= '9') || *text == '_'))
            return false;
    }
    return true;
}

static enum sh_parse_result parse_for(struct parser *ps, struct sh_node *node)
{
    enum sh_parse_result result;
    size_t count = 0;

    ps->pos++;
    if (!valid_name_at(ps))
        return parse_unexpected(ps);
    result = parse_words(ps, node, 1);
    if (result != SH_PARSE_OK)
        return result;
    if (parse_kind(ps, ps->pos) == SH_SEMI)
        ps->pos++;
    else
        parse_skip_newlines(ps);
    if (word_at(ps, "in") && ps->items[ps->pos - 1].kind != SH_SEMI) {
        ps->pos++;
        while (parse_kind(ps, ps->pos + count) == SH_WORD)
            count++;
        result = parse_words(ps, node, count);
        if (result != SH_PARSE_OK)
            return result;
        if (parse_kind(ps, ps->pos) != SH_SEMI && parse_kind(ps, ps->pos) != SH_NEWLINE)
            return parse_unexpected(ps);
        ps->pos++;
    } else {
        static struct sh_token every = {.kind = SH_WORD, .text = "\"$@\""};
        struct parser one = {.items = &every, .count = 1};

        result = parse_words(&one, node, 1);
        if (result != SH_PARSE_OK)
            return parse_fail(ps, result);
    }
    parse_skip_newlines(ps);
    result = parse_expect(ps, "do");
    if (result == SH_PARSE_OK)
        result = parse_list(ps, CLOSE_DONE, &node->left);
    return result == SH_PARSE_OK ? parse_expect(ps, "done") : result;
}

/* The patterns of an item and its list, up to the ";;" or the end of the case. */
static enum sh_parse_result parse_item(struct parser *ps, struct sh_node *item)
{
    enum sh_parse_result result;

    if (parse_kind(ps, ps->pos) == SH_OPEN)
        ps->pos++;
    for (;;) {
        if (parse_kind(ps, ps->pos) != SH_WORD)
            return parse_unexpected(ps);
        result = parse_words(ps, item, 1);
        if (result != SH_PARSE_OK)
            return result;
        if (parse_kind(ps, ps->pos) != SH_PIPE)
            break;
        ps->pos++;
    }
    if (parse_kind(ps, ps->pos) != SH_CLOSE)
        return parse_unexpected(ps);
    ps->pos++;
    result = parse_program(ps, &item->left, CLOSE_ITEM | CLOSE_ESAC);
    if (result != SH_PARSE_OK)
        return result;
    if (!(closer_at(ps) & (CLOSE_ITEM | CLOSE_ESAC)))
        return parse_unexpected(ps);
    item->falls_through = parse_kind(ps, ps->pos) == SH_FALL_THROUGH;
    if (item->falls_through || parse_kind(ps, ps->pos) == SH_DSEMI)
        ps->pos++;
    parse_skip_newlines(ps);
    return SH_PARSE_OK;
}

static enum sh_parse_result parse_case(struct parser *ps, struct sh_node *node)
{
    struct sh_node **item = &node->left;
    enum sh_parse_result result;

    ps->pos++;
    if (parse_kind(ps, ps->pos) != SH_WORD)
        return parse_unexpected(ps);
    result = parse_words(ps, node, 1);
    parse_skip_newlines(ps);
    if (result == SH_PARSE_OK)
        result = parse_expect(ps, "in");
    parse_skip_newlines(ps);
    while (result == SH_PARSE_OK && !word_at(ps, "esac")) {
        result = parse_node(ps, SH_ITEM, item);
        if (result == SH_PARSE_OK)
            result = parse_item(ps, *item);
        if (result == SH_PARSE_OK)
            item = &(*item)->right;
    }
    return result == SH_PARSE_OK ? parse_expect(ps, "esac") : result;
}

/* The kind of compound that begins here, or SH_COMMAND. */
static enum sh_node_kind compound_at(const struct parser *ps)
{
    static const struct {
        const char *text;
        enum sh_node_kind kind;
    } words[] = {
        {"{", SH_GROUP}, {"if", SH_IF}, {"while", SH_WHILE}, {"until", SH_UNTIL},
        {"for", SH_FOR}, {"case", SH_CASE},
    };

    if (parse_kind(ps, ps->pos) == SH_OPEN)
        return SH_SUBSHELL;
    for (size_t i = 0; i < sizeof words / sizeof *words; i++) {
        if (word_at(ps, words[i].text))
            return words[i].kind;
    }
    return SH_COMMAND;
}

/* Fill node, which stays valid to free after any failure. */
static enum sh_parse_result parse_compound_into(struct parser *ps,
    struct sh_node *node)
{
    bool subshell = node->kind == SH_SUBSHELL;
    enum sh_parse_result result;

    switch (node->kind) {
    case SH_IF:
        return parse_if(ps, node);
    case SH_WHILE:
    case SH_UNTIL:
        return parse_loop(ps, node);
    case SH_FOR:
        return parse_for(ps, node);
    case SH_CASE:
        return parse_case(ps, node);
    default:
        ps->pos++;
        result = parse_list(ps, subshell ? CLOSE_PAREN : CLOSE_BRACE, &node->left);
        ps->pos += result == SH_PARSE_OK;
        return result;
    }
}

static enum sh_parse_result parse_compound(struct parser *ps, struct sh_node **out,
    enum sh_node_kind kind)
{
    struct sh_redir **tail;
    struct sh_node *node;
    enum sh_parse_result result;
    size_t opening = ps->items[ps->pos].begin;
    int unused;

    if (ps->nesting >= 128)
        return parse_fail(ps, SH_PARSE_SYNTAX);
    result = parse_node(ps, kind, &node);
    if (result != SH_PARSE_OK)
        return result;
    ps->nesting++;
    result = parse_compound_into(ps, node);
    ps->nesting--;
    tail = &node->redirs;
    while (result == SH_PARSE_OK && (parse_is_redir(parse_kind(ps, ps->pos))
        || parse_io_number(ps, ps->pos, &unused)))
        result = parse_redir(ps, &tail);
    if (result != SH_PARSE_OK) {
        sh_node_free(node);
        return result;
    }
    node->begin = opening;
    node->end = ps->items[ps->pos - 1].end;
    *out = node;
    return SH_PARSE_OK;
}

/* name() compound, with the name and the "(" already seen. */
static enum sh_parse_result parse_function(struct parser *ps, struct sh_node **out)
{
    struct sh_node *node;
    enum sh_parse_result result;
    size_t opening = ps->items[ps->pos].begin;

    if (!valid_name_at(ps)) {
        ps->pos++;
        return parse_fail(ps, SH_PARSE_SYNTAX);
    }
    result = parse_node(ps, SH_FUNCTION, &node);
    if (result != SH_PARSE_OK)
        return result;
    result = parse_words(ps, node, 1);
    if (result == SH_PARSE_OK) {
        ps->pos++;
        if (parse_kind(ps, ps->pos) != SH_CLOSE)
            result = parse_unexpected(ps);
        else
            ps->pos++;
    }
    if (result == SH_PARSE_OK) {
        enum sh_node_kind kind;

        parse_skip_newlines(ps);
        kind = compound_at(ps);
        result = kind == SH_COMMAND ? parse_unexpected(ps)
                                    : parse_compound(ps, &node->left, kind);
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

static enum sh_parse_result parse_command(struct parser *ps,
    struct sh_node **out)
{
    enum sh_token_kind kind = parse_kind(ps, ps->pos);
    enum sh_node_kind compound = compound_at(ps);
    enum sh_parse_result result;
    struct sh_node *node;

    if (kind == SH_END)
        return parse_fail(ps, SH_PARSE_INCOMPLETE);
    if (compound != SH_COMMAND)
        return parse_compound(ps, out, compound);
    if (closer_at(ps) || word_at(ps, "!") || (kind != SH_WORD && !parse_is_redir(kind)))
        return parse_fail(ps, SH_PARSE_SYNTAX);
    if (kind == SH_WORD && parse_kind(ps, ps->pos + 1) == SH_OPEN)
        return parse_function(ps, out);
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
    bool negated = word_at(ps, "!");
    size_t begin = ps->pos < ps->count ? ps->items[ps->pos].begin : 0;
    enum sh_parse_result result;

    ps->pos += negated;
    result = parse_command(ps, &left);

    while (result == SH_PARSE_OK && parse_kind(ps, ps->pos) == SH_PIPE) {
        struct sh_node *right = NULL;

        ps->pos++;
        parse_skip_newlines(ps);
        result = parse_command(ps, &right);
        if (result == SH_PARSE_OK)
            result = parse_extend(ps, SH_PIPELINE, &left, right);
    }
    if (result == SH_PARSE_OK && negated) {
        result = parse_extend(ps, SH_NOT, &left, NULL);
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
                                          unsigned closers)
{
    parse_skip_newlines(ps);
    while (parse_kind(ps, ps->pos) != SH_END && !(closer_at(ps) & closers)) {
        struct sh_node *item = NULL;
        enum sh_parse_result result = parse_and_or(ps, &item);
        enum sh_token_kind separator;
        bool closed;

        if (result != SH_PARSE_OK)
            return result;
        /* parse_and_or stops only at a separator or the end. */
        separator = parse_kind(ps, ps->pos);
        closed = (separator != SH_WORD && (closer_at(ps) & closers))
            || closes_after_compound(ps, closers);
        if (separator != SH_AMP && separator != SH_SEMI && separator != SH_NEWLINE
            && separator != SH_END && !closed) {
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
        if (closed)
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
    enum sh_parse_result result = parse_program(&ps, &root, 0);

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

/*
 * Rotate left children up instead of recursing: long lists make deep trees. Only
 * functions within functions recurse, and the parser limits those.
 */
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
            parse_free_command(node);
            free(node);
        }
        node = next;
    }
}
