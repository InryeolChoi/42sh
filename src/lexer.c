#include "shell.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/*
 * Error offsets: SYNTAX names the offending byte, INCOMPLETE the opening
 * byte of the innermost unfinished construct. Only SH_WORD tokens carry
 * text. An unquoted backslash-newline is not part of any token's text, except
 * inside $(...) and `...`, whose raw source is lexed again when executed.
 */

/* One open construct inside a word: '"', '{' for ${ and '(' for $( or (. */
struct lex_frame {
    char kind;
    bool quoted; /* Governed by double quotes, so ' is an ordinary byte. */
    size_t begin;
};

struct lexer {
    const char *source;
    size_t pos;
    size_t error;
    char *text;
    size_t text_len;
    size_t text_cap;
    struct lex_frame *frames;
    size_t depth;
    size_t frame_cap;
    size_t parens;
    struct sh_tokens *out;
    size_t token_cap;
};

static enum sh_parse_result lex_fail(struct lexer *lx, size_t at,
    enum sh_parse_result result)
{
    lx->error = at;
    return result;
}

/* Make room for one more element; *cap and *items change only on success. */
static bool lex_reserve(void **items, size_t *cap, size_t used, size_t size)
{
    size_t wanted;
    void *grown;

    if (used < *cap)
        return true;
    wanted = *cap ? *cap : 8;
    if (wanted > SIZE_MAX / 2 / size)
        return false;
    wanted *= 2;
    grown = realloc(*items, wanted * size);
    if (!grown)
        return false;
    *items = grown;
    *cap = wanted;
    return true;
}

/* Append the next count source bytes to the current word. */
static enum sh_parse_result lex_take(struct lexer *lx, size_t count)
{
    void *text = lx->text;

    while (count-- > 0) {
        if (!lex_reserve(&text, &lx->text_cap, lx->text_len, 1))
            return lex_fail(lx, lx->pos, SH_PARSE_NOMEM);
        lx->text = text;
        lx->text[lx->text_len++] = lx->source[lx->pos++];
    }
    return SH_PARSE_OK;
}

/* Open a construct starting at begin and take its last introducing byte. */
static enum sh_parse_result lex_push(struct lexer *lx, char kind, size_t begin)
{
    void *frames = lx->frames;
    bool outer = lx->depth > 0 && lx->frames[lx->depth - 1].quoted;

    if (!lex_reserve(&frames, &lx->frame_cap, lx->depth, sizeof *lx->frames))
        return lex_fail(lx, begin, SH_PARSE_NOMEM);
    lx->frames = frames;
    lx->frames[lx->depth].kind = kind;
    lx->frames[lx->depth].quoted = kind == '"' || (kind == '{' && outer);
    lx->frames[lx->depth].begin = begin;
    lx->depth++;
    if (kind == '(')
        lx->parens++;
    return lex_take(lx, 1);
}

static enum sh_parse_result lex_pop(struct lexer *lx)
{
    lx->depth--;
    if (lx->frames[lx->depth].kind == '(')
        lx->parens--;
    return lex_take(lx, 1);
}

static enum sh_parse_result lex_skip_continuations(struct lexer *lx)
{
    const char *source = lx->source;

    while (source[lx->pos] == '\\' && source[lx->pos + 1] == '\n') {
        if (source[lx->pos + 2] == '\0')
            return lex_fail(lx, lx->pos, SH_PARSE_INCOMPLETE);
        lx->pos += 2;
    }
    return SH_PARSE_OK;
}

/* Take a '...' or `...` section, whose contents nest nothing. */
static enum sh_parse_result lex_take_flat(struct lexer *lx, char quote)
{
    size_t end = lx->pos + 1;

    while (lx->source[end] != quote) {
        if (quote == '`' && lx->source[end] == '\\')
            end++;
        if (lx->source[end] == '\0')
            return lex_fail(lx, lx->pos, SH_PARSE_INCOMPLETE);
        end++;
    }
    return lex_take(lx, end + 1 - lx->pos);
}

static enum sh_parse_result lex_take_dollar(struct lexer *lx)
{
    size_t begin = lx->pos;
    enum sh_parse_result result = lex_take(lx, 1);
    char next;

    if (result == SH_PARSE_OK && lx->parens == 0)
        result = lex_skip_continuations(lx);
    if (result != SH_PARSE_OK)
        return result;
    next = lx->source[lx->pos];
    if (next == '{' || next == '(')
        return lex_push(lx, next, begin);
    /* $$ is a complete parameter: its second $ introduces nothing. */
    return next == '$' ? lex_take(lx, 1) : SH_PARSE_OK;
}

static bool lex_is_delimiter(char c)
{
    return c == '\0' || strchr(" \t\n;&|<>()", c) != NULL;
}

/*
 * Does a '<' or '>' at this place open a process substitution? The word then
 * holds the whole of it, as in Bash.
 */
static bool lex_procsub(const struct lexer *lx, char c)
{
    return (c == '<' || c == '>') && lx->source[lx->pos + 1] == '(';
}

static enum sh_parse_result lex_take_word(struct lexer *lx, bool stop_at_close)
{
    enum sh_parse_result result = SH_PARSE_OK;
    bool boundary = stop_at_close; /* Inside $(...), could a comment start here? */

    lx->text_len = 0;
    while (result == SH_PARSE_OK) {
        const struct lex_frame *top =
            lx->depth > 0 ? &lx->frames[lx->depth - 1] : NULL;
        char mode = top ? top->kind : '\0';
        bool comment = boundary && mode == '(';
        char c;

        if (lx->parens == 0) {
            result = lex_skip_continuations(lx);
            if (result != SH_PARSE_OK)
                break;
        }
        c = lx->source[lx->pos];
        if (c == '\0' && top)
            return lex_fail(lx, top->begin, SH_PARSE_INCOMPLETE);
        if (!top && lex_is_delimiter(c) && !lex_procsub(lx, c))
            break;
        boundary = mode == '(' && lex_is_delimiter(c);
        if (c == '\\') {
            if (lx->source[lx->pos + 1] == '\0')
                return lex_fail(lx, lx->pos, SH_PARSE_INCOMPLETE);
            if (mode == '(' && lx->source[lx->pos + 1] == '\n')
                boundary = comment;
            result = lex_take(lx, 2);
        } else if (!top && lex_procsub(lx, c)) {
            /* The '<' or '>' and the list are one word. */
            size_t begin = lx->pos;

            result = lex_take(lx, 1);
            if (result == SH_PARSE_OK)
                result = lex_push(lx, '(', begin);
        } else if (c == '`' || (c == '\'' && !(top && top->quoted))) {
            result = lex_take_flat(lx, c);
        } else if (c == '$') {
            result = lex_take_dollar(lx);
            boundary = lx->depth > 0 && lx->source[lx->pos - 1] == '(';
        } else if (c == '"') {
            result = mode == '"' ? lex_pop(lx) : lex_push(lx, c, lx->pos);
        } else if ((c == '}' && mode == '{') || (c == ')' && mode == '(')) {
            result = lex_pop(lx);
            if (stop_at_close && lx->depth == 0)
                break;
        } else if (c == '(' && mode == '(') {
            result = lex_push(lx, c, lx->pos);
        } else if (c == '#' && comment) {
            result = lex_take(lx, strcspn(lx->source + lx->pos, "\n"));
        } else {
            result = lex_take(lx, 1);
        }
    }
    return result;
}

static enum sh_parse_result lex_emit(struct lexer *lx, enum sh_token_kind kind,
    size_t begin)
{
    void *items = lx->out->items;
    struct sh_token *token;
    char *text = NULL;

    if (!lex_reserve(&items, &lx->token_cap, lx->out->count, sizeof *token))
        return lex_fail(lx, begin, SH_PARSE_NOMEM);
    lx->out->items = items;
    if (kind == SH_WORD) {
        text = malloc(lx->text_len + 1);
        if (!text)
            return lex_fail(lx, begin, SH_PARSE_NOMEM);
        memcpy(text, lx->text, lx->text_len);
        text[lx->text_len] = '\0';
    }
    token = &lx->out->items[lx->out->count++];
    token->kind = kind;
    token->text = text;
    token->begin = begin;
    token->end = lx->pos;
    return SH_PARSE_OK;
}

static enum sh_parse_result lex_operator(struct lexer *lx)
{
    static const struct {
        char first;
        char second;
        enum sh_token_kind kind;
    } operators[] = {
        /* Two-byte operators precede their one-byte prefixes. */
        {'&', '&', SH_AND}, {'&', '\0', SH_AMP},
        {'|', '|', SH_OR}, {'|', '\0', SH_PIPE},
        {'<', '<', SH_HEREDOC}, {'<', '&', SH_DUP_IN}, {'<', '\0', SH_IN},
        {'>', '>', SH_APPEND}, {'>', '&', SH_DUP_OUT}, {'>', '\0', SH_OUT},
        {';', '\0', SH_SEMI}, {'\n', '\0', SH_NEWLINE},
        {'(', '\0', SH_OPEN}, {')', '\0', SH_CLOSE},
    };
    size_t begin = lx->pos;
    char first = lx->source[lx->pos++];

    if (first != ';' && first != '\n' && first != '(' && first != ')') {
        enum sh_parse_result result = lex_skip_continuations(lx);

        if (result != SH_PARSE_OK)
            return result;
    }
    for (size_t i = 0; i < sizeof operators / sizeof *operators; i++) {
        if (operators[i].first != first)
            continue;
        if (operators[i].second == '\0')
            return lex_emit(lx, operators[i].kind, begin);
        if (operators[i].second == lx->source[lx->pos]) {
            lx->pos++;
            if (operators[i].kind == SH_HEREDOC
                && lx->source[lx->pos] == '-') {
                lx->pos++;
                return lex_emit(lx, SH_HEREDOC_STRIP, begin);
            }
            return lex_emit(lx, operators[i].kind, begin);
        }
    }
    return lex_fail(lx, begin, SH_PARSE_SYNTAX);
}

static enum sh_parse_result lex_all(struct lexer *lx)
{
    for (;;) {
        enum sh_parse_result result = lex_skip_continuations(lx);
        size_t begin = lx->pos;
        char c = lx->source[begin];

        if (result != SH_PARSE_OK)
            return result;
        if (c == '\0')
            return lex_emit(lx, SH_END, begin);
        if (c == ' ' || c == '\t') {
            lx->pos++;
        } else if (c == '#') {
            lx->pos += strcspn(lx->source + begin, "\n");
        } else if (lex_is_delimiter(c) && !lex_procsub(lx, c)) {
            result = lex_operator(lx);
        } else {
            result = lex_take_word(lx, false);
            if (result == SH_PARSE_OK)
                result = lex_emit(lx, SH_WORD, begin);
        }
        if (result != SH_PARSE_OK)
            return result;
    }
}

const char *sh_substitution_end(const char *source)
{
    struct lexer lx = {.source = source};
    enum sh_parse_result result = lex_take_dollar(&lx);

    if (result == SH_PARSE_OK)
        result = lex_take_word(&lx, true);
    free(lx.text);
    free(lx.frames);
    return result == SH_PARSE_OK && lx.depth == 0 ? source + lx.pos : NULL;
}

enum sh_parse_result sh_lex(const char *source, struct sh_tokens *out,
    size_t *error)
{
    struct lexer lx = {.source = source, .out = out};
    enum sh_parse_result result;

    out->items = NULL;
    out->count = 0;
    result = lex_all(&lx);
    free(lx.text);
    free(lx.frames);
    if (result != SH_PARSE_OK) {
        sh_tokens_free(out);
        if (error)
            *error = lx.error;
    }
    return result;
}

void sh_tokens_free(struct sh_tokens *tokens)
{
    if (!tokens)
        return;
    for (size_t i = 0; i < tokens->count; i++)
        free(tokens->items[i].text);
    free(tokens->items);
    tokens->items = NULL;
    tokens->count = 0;
}
