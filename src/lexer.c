#include "shell.h"
#include "heredoc.h"
#include "position.h"
#include "quote.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/*
 * Error offsets: SYNTAX names the offending byte, INCOMPLETE the opening
 * byte of the innermost unfinished construct. Only SH_WORD tokens carry
 * text. An unquoted backslash-newline is not part of any token's text, except
 * inside $(...) and `...`, whose raw source is lexed again when executed.
 */

/*
 * One open construct inside a word: '"', '{' for ${, '(' for $( or ( and 'A'
 * for the expression of an arithmetic expansion.
 */
struct lex_frame {
    char kind;
    bool quoted; /* Governed by double quotes, so ' is an ordinary byte. */
    size_t begin;
    /* For a list of commands, whose ")" may also be that of a case. */
    struct sh_position position;
    bool in_word;
    size_t word;
};

/* A here-document of a substitution whose body has not been reached yet. */
struct lex_document {
    char *delimiter;
    bool strip;
    size_t substitution; /* The frame it belongs to. */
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
    struct lex_document *documents;
    size_t document_count;
    size_t document_cap;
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

/* The rest of a $'...' that starts at begin, from its opening quote on. */
static enum sh_parse_result lex_take_dollar_quote(struct lexer *lx, size_t begin)
{
    const char *end = sh_dollar_quote_end(lx->source + lx->pos + 1);

    if (!end)
        return lex_fail(lx, begin, SH_PARSE_INCOMPLETE);
    return lex_take(lx, (size_t)(end - lx->source) - lx->pos);
}

/* Open a construct starting at begin and take its last introducing byte. */
static enum sh_parse_result lex_push(struct lexer *lx, char kind, size_t begin)
{
    void *frames = lx->frames;
    bool outer = lx->depth > 0 && lx->frames[lx->depth - 1].quoted;

    if (!lex_reserve(&frames, &lx->frame_cap, lx->depth, sizeof *lx->frames))
        return lex_fail(lx, begin, SH_PARSE_NOMEM);
    lx->frames = frames;
    lx->frames[lx->depth] = (struct lex_frame){.position = SH_POSITION_START};
    lx->frames[lx->depth].kind = kind;
    lx->frames[lx->depth].quoted = kind == '"' || (kind == '{' && outer);
    lx->frames[lx->depth].begin = begin;
    lx->depth++;
    if (kind == '(' || kind == 'A')
        lx->parens++;
    return lex_take(lx, 1);
}

/* Forget the pending here-documents from the given one on. */
static void lex_drop_documents(struct lexer *lx, size_t first)
{
    while (lx->document_count > first)
        free(lx->documents[--lx->document_count].delimiter);
}

static void lex_release(struct lexer *lx)
{
    lex_drop_documents(lx, 0);
    free(lx->documents);
    free(lx->text);
    free(lx->frames);
}

static enum sh_parse_result lex_pop(struct lexer *lx)
{
    size_t kept = lx->document_count;

    lx->depth--;
    while (kept > 0 && lx->documents[kept - 1].substitution >= lx->depth)
        kept--;
    lex_drop_documents(lx, kept);
    if (lx->frames[lx->depth].kind == '(' || lx->frames[lx->depth].kind == 'A')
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
    if (next == '{')
        return lex_push(lx, next, begin);
    if (next == '(') {
        result = lex_push(lx, next, begin);
        /* The expression of an arithmetic expansion is no command list. */
        if (result == SH_PARSE_OK && lx->source[lx->pos] == '(')
            result = lex_push(lx, 'A', lx->pos);
        return result;
    }
    if (next == '\'' && !(lx->depth > 0 && lx->frames[lx->depth - 1].quoted))
        return lex_take_dollar_quote(lx, begin);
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

/*
 * The frame of the substitution that holds the current place. Subshells
 * inside it share its lines, and so its here-documents.
 */
static size_t lex_substitution(const struct lexer *lx)
{
    size_t frame = lx->depth - 1;

    while (frame > 0 && lx->source[lx->frames[frame].begin] == '('
        && lx->frames[frame - 1].kind == '(')
        frame--;
    return frame;
}

/* Take the raw delimiter of a here-document, up to an unquoted blank or
   operator. */
static enum sh_parse_result lex_take_delimiter(struct lexer *lx)
{
    enum sh_parse_result result = SH_PARSE_OK;
    char quote = '\0';

    while (result == SH_PARSE_OK && lx->source[lx->pos]) {
        char c = lx->source[lx->pos];

        if (!quote && lex_is_delimiter(c))
            break;
        if (!quote && c == '$' && lx->source[lx->pos + 1] == '\'') {
            result = lex_take(lx, 1);
            if (result == SH_PARSE_OK)
                result = lex_take_dollar_quote(lx, lx->pos - 1);
            continue;
        }
        if (c == quote)
            quote = '\0';
        else if (!quote && (c == '\'' || c == '"'))
            quote = c;
        else if (c == '\\' && quote != '\'' && lx->source[lx->pos + 1])
            result = lex_take(lx, 1);
        if (result == SH_PARSE_OK)
            result = lex_take(lx, 1);
    }
    return result;
}

/*
 * A "<<" inside a substitution. The rest of its line is ordinary text, and
 * the body follows the next newline, so only the delimiter is noted here.
 */
static enum sh_parse_result lex_take_heredoc(struct lexer *lx)
{
    enum sh_parse_result result = lex_take(lx, 2);
    void *documents = lx->documents;
    struct lex_document document = {.substitution = lex_substitution(lx)};
    size_t begin;
    char *raw;

    if (result == SH_PARSE_OK && lx->source[lx->pos] == '-') {
        document.strip = true;
        result = lex_take(lx, 1);
    }
    while (result == SH_PARSE_OK
        && (lx->source[lx->pos] == ' ' || lx->source[lx->pos] == '\t'))
        result = lex_take(lx, 1);
    begin = lx->pos;
    if (result == SH_PARSE_OK)
        result = lex_take_delimiter(lx);
    /* Without a word there is no document; the list is refused later. */
    if (result != SH_PARSE_OK || lx->pos == begin)
        return result;
    if (!lex_reserve(&documents, &lx->document_cap, lx->document_count,
        sizeof *lx->documents))
        return lex_fail(lx, begin, SH_PARSE_NOMEM);
    lx->documents = documents;
    raw = malloc(lx->pos - begin + 1);
    document.delimiter = malloc(lx->pos - begin + 1);
    if (!raw || !document.delimiter) {
        free(raw);
        free(document.delimiter);
        return lex_fail(lx, begin, SH_PARSE_NOMEM);
    }
    memcpy(raw, lx->source + begin, lx->pos - begin);
    raw[lx->pos - begin] = '\0';
    sh_heredoc_delimiter(raw, document.delimiter);
    free(raw);
    lx->documents[lx->document_count++] = document;
    return SH_PARSE_OK;
}

/*
 * Take one body as it is, with the line that ends it. As in Bash, the ")" of
 * the substitution may follow the delimiter on that line.
 */
static enum sh_parse_result lex_take_body(struct lexer *lx,
    const struct lex_document *document)
{
    enum sh_parse_result result = SH_PARSE_OK;
    size_t wanted = strlen(document->delimiter);

    while (result == SH_PARSE_OK) {
        const char *line = lx->source + lx->pos;
        size_t length = strcspn(line, "\n");
        size_t tabs = document->strip ? strspn(line, "\t") : 0;

        if (strncmp(line + tabs, document->delimiter, wanted) == 0
            && line[tabs + wanted] == ')')
            return lex_take(lx, tabs + wanted);
        if (line[length] == '\0')
            return lex_fail(lx, lx->pos, SH_PARSE_INCOMPLETE);
        result = lex_take(lx, length + 1);
        if (length == tabs + wanted
            && memcmp(line + tabs, document->delimiter, wanted) == 0)
            break;
    }
    return result;
}

/* A newline in a list: the bodies of the here-documents before it follow. */
static enum sh_parse_result lex_take_bodies(struct lexer *lx)
{
    enum sh_parse_result result = lex_take(lx, 1);
    size_t substitution = lex_substitution(lx);
    size_t first = lx->document_count;

    while (first > 0 && lx->documents[first - 1].substitution == substitution)
        first--;
    for (size_t i = first; result == SH_PARSE_OK && i < lx->document_count; i++)
        result = lex_take_body(lx, &lx->documents[i]);
    lex_drop_documents(lx, first);
    return result;
}

/*
 * Follow the commands of a list inside a word up to the byte at the current
 * place, which is not part of a comment.
 */
static void lex_follow(struct lexer *lx, struct lex_frame *frame)
{
    const char *at = lx->source + lx->pos;
    size_t length = lx->pos - frame->word;
    const char *word = lx->source + frame->word;
    /* The second byte of an operator like ">&". */
    bool joined = lx->pos > 0 && (at[-1] == '<' || at[-1] == '>');

    if (!lex_is_delimiter(*at) || lex_procsub(lx, *at)) {
        if (!frame->in_word && !(at[0] == '\\' && at[1] == '\n')) {
            frame->in_word = true;
            frame->word = lx->pos;
        }
        return;
    }
    if (frame->in_word)
        sh_position_word(&frame->position, word, length,
            (*at == '<' || *at == '>') && strspn(word, "0123456789") >= length);
    frame->in_word = false;
    if (*at == '\n')
        sh_position_operator(&frame->position, SH_NEWLINE);
    else if (*at == '<' || *at == '>')
        sh_position_operator(&frame->position, SH_OUT);
    else if (*at == ';')
        sh_position_operator(&frame->position,
            at[1] == ';' || at[1] == '&' ? SH_DSEMI : SH_SEMI);
    else if ((*at == '&' || *at == '|') && !joined)
        sh_position_operator(&frame->position, *at == '|' ? SH_PIPE : SH_AMP);
}

static enum sh_parse_result lex_take_word(struct lexer *lx, bool stop_at_close)
{
    enum sh_parse_result result = SH_PARSE_OK;
    bool boundary = stop_at_close; /* Inside $(...), could a comment start here? */

    lx->text_len = 0;
    while (result == SH_PARSE_OK) {
        struct lex_frame *top =
            lx->depth > 0 ? &lx->frames[lx->depth - 1] : NULL;
        char mode = top ? top->kind : '\0';
        bool list = mode == '(' || mode == 'A';
        bool comment = boundary && list;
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
        boundary = list && lex_is_delimiter(c);
        if (mode == '(' && !(c == '#' && comment))
            lex_follow(lx, top);
        if (c == '\\') {
            if (lx->source[lx->pos + 1] == '\0')
                return lex_fail(lx, lx->pos, SH_PARSE_INCOMPLETE);
            if (list && lx->source[lx->pos + 1] == '\n')
                boundary = comment;
            result = lex_take(lx, 2);
        } else if (mode == '(' && c == '<' && lx->source[lx->pos + 1] == '<') {
            result = lex_take_heredoc(lx);
            /* It has taken the operand, too. */
            top->position.operand = false;
            boundary = false;
        } else if ((!top || mode == '(') && lex_procsub(lx, c)) {
            /* The '<' or '>' and the list are one word. */
            size_t begin = lx->pos;

            result = lex_take(lx, 1);
            if (result == SH_PARSE_OK) {
                result = lex_push(lx, '(', begin);
                /* The list is a command, so a comment may start in it. */
                boundary = true;
            }
        } else if (c == '`' || (c == '\'' && !(top && top->quoted))) {
            result = lex_take_flat(lx, c);
        } else if (c == '$') {
            result = lex_take_dollar(lx);
            boundary = lx->depth > 0 && lx->source[lx->pos - 1] == '(';
        } else if (c == '"') {
            result = mode == '"' ? lex_pop(lx) : lex_push(lx, c, lx->pos);
        } else if (mode == '(' && c == '\n') {
            result = lex_take_bodies(lx);
        } else if (mode == '(' && c == ';'
            && (lx->source[lx->pos + 1] == ';' || lx->source[lx->pos + 1] == '&')) {
            result = lex_take(lx, 2);
        } else if (mode == '(' && (c == '(' || c == ')')
            && sh_position_in_pattern(&top->position)) {
            sh_position_operator(&top->position, c == '(' ? SH_OPEN : SH_CLOSE);
            result = lex_take(lx, 1);
        } else if ((c == '}' && mode == '{')
            || (c == ')' && list)) {
            result = lex_pop(lx);
            if (stop_at_close && lx->depth == 0)
                break;
            /* The end of a subshell or of the "()" of a function. */
            if (lx->depth > 0 && !lx->frames[lx->depth - 1].in_word)
                sh_position_operator(&lx->frames[lx->depth - 1].position, SH_CLOSE);
        } else if (c == '(' && list) {
            /* Inside an expression the parentheses are no command list. */
            result = lex_push(lx, mode, lx->pos);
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
        {'<', '<', SH_HEREDOC}, {'<', '&', SH_DUP_IN}, {'<', '>', SH_READ_WRITE},
        {'<', '\0', SH_IN}, {'>', '|', SH_CLOBBER},
        {'>', '>', SH_APPEND}, {'>', '&', SH_DUP_OUT}, {'>', '\0', SH_OUT},
        {';', ';', SH_DSEMI}, {';', '&', SH_FALL_THROUGH}, {';', '\0', SH_SEMI},
        {'\n', '\0', SH_NEWLINE},
        {'(', '\0', SH_OPEN}, {')', '\0', SH_CLOSE},
    };
    size_t begin = lx->pos;
    char first = lx->source[lx->pos++];

    if (first != '\n' && first != '(' && first != ')') {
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

/* Emit one token, which is SH_END at the end. */
static enum sh_parse_result lex_next(struct lexer *lx)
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
            return lex_operator(lx);
        } else {
            result = lex_take_word(lx, false);
            return result == SH_PARSE_OK ? lex_emit(lx, SH_WORD, begin) : result;
        }
    }
}

static enum sh_parse_result lex_all(struct lexer *lx)
{
    enum sh_parse_result result;

    do {
        result = lex_next(lx);
    } while (result == SH_PARSE_OK
        && lx->out->items[lx->out->count - 1].kind != SH_END);
    return result;
}

const char *sh_substitution_end(const char *source)
{
    struct lexer lx = {.source = source};
    enum sh_parse_result result = lex_take_dollar(&lx);

    if (result == SH_PARSE_OK)
        result = lex_take_word(&lx, true);
    lex_release(&lx);
    return result == SH_PARSE_OK && lx.depth == 0 ? source + lx.pos : NULL;
}

/*
 * The end of a process substitution, whose text begins with "<(" or ">(" .
 * The rule is the one of the lexer, so that the list ends where the word
 * that holds it ends.
 */
const char *sh_procsub_end(const char *source)
{
    struct lexer lx = {.source = source};
    enum sh_parse_result result = lex_take(&lx, 1);

    if (result == SH_PARSE_OK)
        result = lex_push(&lx, '(', 0);
    if (result == SH_PARSE_OK)
        result = lex_take_word(&lx, true);
    lex_release(&lx);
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
    lex_release(&lx);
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

enum sh_parse_result sh_lex_token(const char *source, struct sh_token *token)
{
    struct sh_tokens tokens = {0};
    struct lexer lx = {.source = source, .out = &tokens};
    enum sh_parse_result result = lex_next(&lx);

    lex_release(&lx);
    if (result == SH_PARSE_OK) {
        *token = tokens.items[0];
        free(tokens.items);
    } else {
        sh_tokens_free(&tokens);
    }
    return result;
}
