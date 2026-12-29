#include "shell.h"
#include "heredoc.h"
#include "position.h"
#include "quote.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

struct lex_frame {
    char kind;
    bool quoted;
    size_t begin;
    struct sh_position position;
    bool in_word;
    size_t word;
};

struct lex_document {
    char *delimiter;
    bool strip;
    size_t substitution;
};

struct lexer {
    const char *source;
    size_t pos;
    size_t error;
    char *text;
    size_t text_length;
    size_t text_capacity;
    struct lex_frame *frames;
    size_t depth;
    size_t frame_capacity;
    size_t parens;
    struct lex_document *documents;
    size_t document_count;
    size_t document_capacity;
    struct sh_tokens *out;
    size_t token_capacity;
};

static enum sh_parse_result stop_lexing(struct lexer *lexer, size_t at,
    enum sh_parse_result result)
{
    lexer->error = at;
    return result;
}

static bool reserve_item(void **items, size_t *capacity, size_t used, size_t size)
{
    size_t wanted;
    void *grown;

    if (used < *capacity)
        return true;
    wanted = *capacity ? *capacity : 8;
    if (wanted > SIZE_MAX / 2 / size)
        return false;
    wanted *= 2;
    grown = realloc(*items, wanted * size);
    if (!grown)
        return false;
    *items = grown;
    *capacity = wanted;
    return true;
}

static enum sh_parse_result take_bytes(struct lexer *lexer, size_t count)
{
    void *text = lexer->text;

    while (count-- > 0) {
        if (!reserve_item(&text, &lexer->text_capacity, lexer->text_length, 1))
            return stop_lexing(lexer, lexer->pos, SH_PARSE_NOMEM);
        lexer->text = text;
        lexer->text[lexer->text_length++] = lexer->source[lexer->pos++];
    }
    return SH_PARSE_OK;
}

static enum sh_parse_result take_dollar_quote(struct lexer *lexer, size_t begin)
{
    const char *end = sh_dollar_quote_end(lexer->source + lexer->pos + 1);

    if (!end)
        return stop_lexing(lexer, begin, SH_PARSE_INCOMPLETE);
    return take_bytes(lexer, (size_t)(end - lexer->source) - lexer->pos);
}

static enum sh_parse_result open_construct(struct lexer *lexer, char kind, size_t begin)
{
    void *frames = lexer->frames;
    bool outer = lexer->depth > 0 && lexer->frames[lexer->depth - 1].quoted;

    if (!reserve_item(&frames, &lexer->frame_capacity, lexer->depth, sizeof *lexer->frames))
        return stop_lexing(lexer, begin, SH_PARSE_NOMEM);
    lexer->frames = frames;
    lexer->frames[lexer->depth] = (struct lex_frame){.position = SH_POSITION_START};
    lexer->frames[lexer->depth].kind = kind;
    lexer->frames[lexer->depth].quoted = kind == '"' || (kind == '{' && outer);
    lexer->frames[lexer->depth].begin = begin;
    lexer->depth++;
    if (kind == '(' || kind == 'A')
        lexer->parens++;
    return take_bytes(lexer, 1);
}

static void drop_pending_heredocs(struct lexer *lexer, size_t first)
{
    while (lexer->document_count > first)
        free(lexer->documents[--lexer->document_count].delimiter);
}

static void free_lexer(struct lexer *lexer)
{
    drop_pending_heredocs(lexer, 0);
    free(lexer->documents);
    free(lexer->text);
    free(lexer->frames);
}

static enum sh_parse_result close_construct(struct lexer *lexer)
{
    size_t kept = lexer->document_count;

    lexer->depth--;
    while (kept > 0 && lexer->documents[kept - 1].substitution >= lexer->depth)
        kept--;
    drop_pending_heredocs(lexer, kept);
    if (lexer->frames[lexer->depth].kind == '(' || lexer->frames[lexer->depth].kind == 'A')
        lexer->parens--;
    return take_bytes(lexer, 1);
}

static enum sh_parse_result skip_line_continuations(struct lexer *lexer)
{
    const char *source = lexer->source;

    while (source[lexer->pos] == '\\' && source[lexer->pos + 1] == '\n') {
        if (source[lexer->pos + 2] == '\0')
            return stop_lexing(lexer, lexer->pos, SH_PARSE_INCOMPLETE);
        lexer->pos += 2;
    }
    return SH_PARSE_OK;
}

static enum sh_parse_result take_flat_quote(struct lexer *lexer, char quote)
{
    size_t end = lexer->pos + 1;

    while (lexer->source[end] != quote) {
        if (quote == '`' && lexer->source[end] == '\\')
            end++;
        if (lexer->source[end] == '\0')
            return stop_lexing(lexer, lexer->pos, SH_PARSE_INCOMPLETE);
        end++;
    }
    return take_bytes(lexer, end + 1 - lexer->pos);
}

static enum sh_parse_result take_dollar(struct lexer *lexer)
{
    size_t begin = lexer->pos;
    enum sh_parse_result result = take_bytes(lexer, 1);
    char next;

    if (result == SH_PARSE_OK && lexer->parens == 0)
        result = skip_line_continuations(lexer);
    if (result != SH_PARSE_OK)
        return result;
    next = lexer->source[lexer->pos];
    if (next == '{')
        return open_construct(lexer, next, begin);
    if (next == '(') {
        result = open_construct(lexer, next, begin);
        if (result == SH_PARSE_OK && lexer->source[lexer->pos] == '(')
            result = open_construct(lexer, 'A', lexer->pos);
        return result;
    }
    if (next == '\'' && !(lexer->depth > 0 && lexer->frames[lexer->depth - 1].quoted))
        return take_dollar_quote(lexer, begin);
    return next == '$' ? take_bytes(lexer, 1) : SH_PARSE_OK;
}

static bool is_word_delimiter(char c)
{
    return c == '\0' || strchr(" \t\n;&|<>()", c) != NULL;
}

static bool is_at_process_substitution(const struct lexer *lexer, char c)
{
    return (c == '<' || c == '>') && lexer->source[lexer->pos + 1] == '(';
}

static size_t find_enclosing_substitution(const struct lexer *lexer)
{
    size_t frame = lexer->depth - 1;

    while (frame > 0 && lexer->source[lexer->frames[frame].begin] == '('
        && lexer->frames[frame - 1].kind == '(')
        frame--;
    return frame;
}

static enum sh_parse_result take_heredoc_delimiter(struct lexer *lexer)
{
    enum sh_parse_result result = SH_PARSE_OK;
    char quote = '\0';

    while (result == SH_PARSE_OK && lexer->source[lexer->pos]) {
        char c = lexer->source[lexer->pos];

        if (!quote && is_word_delimiter(c))
            break;
        if (!quote && c == '$' && lexer->source[lexer->pos + 1] == '\'') {
            result = take_bytes(lexer, 1);
            if (result == SH_PARSE_OK)
                result = take_dollar_quote(lexer, lexer->pos - 1);
            continue;
        }
        if (c == quote)
            quote = '\0';
        else if (!quote && (c == '\'' || c == '"'))
            quote = c;
        else if (c == '\\' && quote != '\'' && lexer->source[lexer->pos + 1])
            result = take_bytes(lexer, 1);
        if (result == SH_PARSE_OK)
            result = take_bytes(lexer, 1);
    }
    return result;
}

static enum sh_parse_result take_heredoc_operator(struct lexer *lexer)
{
    enum sh_parse_result result = take_bytes(lexer, 2);
    void *documents = lexer->documents;
    struct lex_document document = {.substitution = find_enclosing_substitution(lexer)};
    size_t begin;
    char *raw;

    if (result == SH_PARSE_OK && lexer->source[lexer->pos] == '-') {
        document.strip = true;
        result = take_bytes(lexer, 1);
    }
    while (result == SH_PARSE_OK
        && (lexer->source[lexer->pos] == ' ' || lexer->source[lexer->pos] == '\t'))
        result = take_bytes(lexer, 1);
    begin = lexer->pos;
    if (result == SH_PARSE_OK)
        result = take_heredoc_delimiter(lexer);
    if (result != SH_PARSE_OK || lexer->pos == begin)
        return result;
    if (!reserve_item(&documents, &lexer->document_capacity, lexer->document_count,
        sizeof *lexer->documents))
        return stop_lexing(lexer, begin, SH_PARSE_NOMEM);
    lexer->documents = documents;
    raw = malloc(lexer->pos - begin + 1);
    document.delimiter = malloc(lexer->pos - begin + 1);
    if (!raw || !document.delimiter) {
        free(raw);
        free(document.delimiter);
        return stop_lexing(lexer, begin, SH_PARSE_NOMEM);
    }
    memcpy(raw, lexer->source + begin, lexer->pos - begin);
    raw[lexer->pos - begin] = '\0';
    sh_heredoc_unquote_delimiter(raw, document.delimiter);
    free(raw);
    lexer->documents[lexer->document_count++] = document;
    return SH_PARSE_OK;
}

static enum sh_parse_result take_heredoc_body(struct lexer *lexer,
    const struct lex_document *document)
{
    enum sh_parse_result result = SH_PARSE_OK;
    size_t wanted = strlen(document->delimiter);

    while (result == SH_PARSE_OK) {
        const char *line = lexer->source + lexer->pos;
        size_t length = strcspn(line, "\n");
        size_t tabs = 0;

        if (document->strip)
            tabs = strspn(line, "\t");
        if (strncmp(line + tabs, document->delimiter, wanted) == 0
            && line[tabs + wanted] == ')')
            return take_bytes(lexer, tabs + wanted);
        if (line[length] == '\0')
            return stop_lexing(lexer, lexer->pos, SH_PARSE_INCOMPLETE);
        result = take_bytes(lexer, length + 1);
        if (length == tabs + wanted
            && memcmp(line + tabs, document->delimiter, wanted) == 0)
            break;
    }
    return result;
}

static enum sh_parse_result take_pending_heredoc_bodies(struct lexer *lexer)
{
    enum sh_parse_result result = take_bytes(lexer, 1);
    size_t substitution = find_enclosing_substitution(lexer);
    size_t first = lexer->document_count;

    while (first > 0 && lexer->documents[first - 1].substitution == substitution)
        first--;
    for (size_t i = first; result == SH_PARSE_OK && i < lexer->document_count; i++)
        result = take_heredoc_body(lexer, &lexer->documents[i]);
    drop_pending_heredocs(lexer, first);
    return result;
}

static void follow_command_position(struct lexer *lexer, struct lex_frame *frame)
{
    const char *at = lexer->source + lexer->pos;
    size_t length = lexer->pos - frame->word;
    const char *word = lexer->source + frame->word;
    bool joined = lexer->pos > 0 && (at[-1] == '<' || at[-1] == '>');

    if (!is_word_delimiter(*at) || is_at_process_substitution(lexer, *at)) {
        if (!frame->in_word && !(at[0] == '\\' && at[1] == '\n')) {
            frame->in_word = true;
            frame->word = lexer->pos;
        }
        return;
    }
    if (frame->in_word)
        sh_position_pass_word(&frame->position, word, length,
            (*at == '<' || *at == '>') && strspn(word, "0123456789") >= length);
    frame->in_word = false;
    if (*at == '\n')
        sh_position_pass_operator(&frame->position, SH_NEWLINE);
    else if (*at == '<' || *at == '>')
        sh_position_pass_operator(&frame->position, SH_OUT);
    else if (*at == ';' && (at[1] == ';' || at[1] == '&'))
        sh_position_pass_operator(&frame->position, SH_DSEMI);
    else if (*at == ';')
        sh_position_pass_operator(&frame->position, SH_SEMI);
    else if (*at == '|' && !joined)
        sh_position_pass_operator(&frame->position, SH_PIPE);
    else if (*at == '&' && !joined)
        sh_position_pass_operator(&frame->position, SH_AMP);
}

struct word_position {
    struct lex_frame *top;
    char mode;
    char byte;
    char next;
    bool in_list;
    bool may_begin_comment;
};

static struct word_position current_position(const struct lexer *lexer, bool after_boundary)
{
    struct word_position at = {.byte = lexer->source[lexer->pos]};

    if (at.byte != '\0')
        at.next = lexer->source[lexer->pos + 1];
    if (lexer->depth > 0) {
        at.top = &lexer->frames[lexer->depth - 1];
        at.mode = at.top->kind;
    }
    at.in_list = at.mode == '(' || at.mode == 'A';
    at.may_begin_comment = after_boundary && at.in_list;
    return at;
}

static bool opens_process_substitution(const struct lexer *lexer, const struct word_position *at)
{
    return (!at->top || at->mode == '(') && is_at_process_substitution(lexer, at->byte);
}

static bool closes_construct(const struct word_position *at)
{
    return (at->byte == '}' && at->mode == '{') || (at->byte == ')' && at->in_list);
}

static enum sh_parse_result take_process_substitution(struct lexer *lexer)
{
    size_t begin = lexer->pos;
    enum sh_parse_result result = take_bytes(lexer, 1);

    if (result != SH_PARSE_OK)
        return result;
    return open_construct(lexer, '(', begin);
}

static enum sh_parse_result take_construct_end(struct lexer *lexer)
{
    enum sh_parse_result result = close_construct(lexer);
    struct lex_frame *outer;

    if (lexer->depth == 0)
        return result;
    outer = &lexer->frames[lexer->depth - 1];
    if (!outer->in_word)
        sh_position_pass_operator(&outer->position, SH_CLOSE);
    return result;
}

static enum sh_parse_result take_list_byte(struct lexer *lexer, const struct word_position *at)
{
    if (at->byte == '\n')
        return take_pending_heredoc_bodies(lexer);
    if (at->byte == ';' && (at->next == ';' || at->next == '&'))
        return take_bytes(lexer, 2);
    if (at->byte == '(' && sh_position_in_pattern(&at->top->position)) {
        sh_position_pass_operator(&at->top->position, SH_OPEN);
        return take_bytes(lexer, 1);
    }
    if (at->byte == ')' && sh_position_in_pattern(&at->top->position)) {
        sh_position_pass_operator(&at->top->position, SH_CLOSE);
        return take_bytes(lexer, 1);
    }
    if (at->byte == ')')
        return take_construct_end(lexer);
    if (at->byte == '(')
        return open_construct(lexer, '(', lexer->pos);
    return take_bytes(lexer, 1);
}

static enum sh_parse_result take_word_part(struct lexer *lexer, const struct word_position *at,
    bool *boundary)
{
    enum sh_parse_result result;

    if (at->byte == '\\') {
        if (at->next == '\0')
            return stop_lexing(lexer, lexer->pos, SH_PARSE_INCOMPLETE);
        if (at->in_list && at->next == '\n')
            *boundary = at->may_begin_comment;
        return take_bytes(lexer, 2);
    }
    if (at->mode == '(' && at->byte == '<' && at->next == '<') {
        result = take_heredoc_operator(lexer);
        at->top->position.operand = false;
        *boundary = false;
        return result;
    }
    if (opens_process_substitution(lexer, at)) {
        *boundary = true;
        return take_process_substitution(lexer);
    }
    if (at->byte == '`' || (at->byte == '\'' && !(at->top && at->top->quoted)))
        return take_flat_quote(lexer, at->byte);
    if (at->byte == '$') {
        result = take_dollar(lexer);
        *boundary = lexer->depth > 0 && lexer->source[lexer->pos - 1] == '(';
        return result;
    }
    if (at->byte == '"' && at->mode == '"')
        return close_construct(lexer);
    if (at->byte == '"')
        return open_construct(lexer, '"', lexer->pos);
    if (at->byte == '#' && at->may_begin_comment)
        return take_bytes(lexer, strcspn(lexer->source + lexer->pos, "\n"));
    if (at->mode == '(')
        return take_list_byte(lexer, at);
    if (closes_construct(at))
        return take_construct_end(lexer);
    if (at->byte == '(' && at->in_list)
        return open_construct(lexer, at->mode, lexer->pos);
    return take_bytes(lexer, 1);
}

static enum sh_parse_result take_word(struct lexer *lexer, bool stop_at_close)
{
    enum sh_parse_result result = SH_PARSE_OK;
    bool boundary = stop_at_close;

    lexer->text_length = 0;
    while (result == SH_PARSE_OK) {
        struct word_position at;
        bool closes;

        if (lexer->parens == 0) {
            result = skip_line_continuations(lexer);
            if (result != SH_PARSE_OK)
                break;
        }
        at = current_position(lexer, boundary);
        if (at.byte == '\0' && at.top)
            return stop_lexing(lexer, at.top->begin, SH_PARSE_INCOMPLETE);
        if (!at.top && is_word_delimiter(at.byte) && !is_at_process_substitution(lexer, at.byte))
            break;
        if (at.mode == '(' && !(at.byte == '#' && at.may_begin_comment))
            follow_command_position(lexer, at.top);
        boundary = at.in_list && is_word_delimiter(at.byte);
        closes = closes_construct(&at);
        result = take_word_part(lexer, &at, &boundary);
        if (closes && stop_at_close && lexer->depth == 0)
            break;
    }
    return result;
}

static enum sh_parse_result add_token(struct lexer *lexer, enum sh_token_kind kind,
    size_t begin)
{
    void *items = lexer->out->items;
    struct sh_token *token;
    char *text = NULL;

    if (!reserve_item(&items, &lexer->token_capacity, lexer->out->count, sizeof *token))
        return stop_lexing(lexer, begin, SH_PARSE_NOMEM);
    lexer->out->items = items;
    if (kind == SH_WORD) {
        text = malloc(lexer->text_length + 1);
        if (!text)
            return stop_lexing(lexer, begin, SH_PARSE_NOMEM);
        memcpy(text, lexer->text, lexer->text_length);
        text[lexer->text_length] = '\0';
    }
    token = &lexer->out->items[lexer->out->count++];
    token->kind = kind;
    token->text = text;
    token->begin = begin;
    token->end = lexer->pos;
    return SH_PARSE_OK;
}

static enum sh_parse_result take_operator(struct lexer *lexer)
{
    static const struct {
        char first;
        char second;
        enum sh_token_kind kind;
    } operators[] = {
        {'&', '&', SH_AND}, {'&', '\0', SH_AMP},
        {'|', '|', SH_OR}, {'|', '\0', SH_PIPE},
        {'<', '<', SH_HEREDOC}, {'<', '&', SH_DUP_IN}, {'<', '>', SH_READ_WRITE},
        {'<', '\0', SH_IN}, {'>', '|', SH_CLOBBER},
        {'>', '>', SH_APPEND}, {'>', '&', SH_DUP_OUT}, {'>', '\0', SH_OUT},
        {';', ';', SH_DSEMI}, {';', '&', SH_FALL_THROUGH}, {';', '\0', SH_SEMI},
        {'\n', '\0', SH_NEWLINE},
        {'(', '\0', SH_OPEN}, {')', '\0', SH_CLOSE},
    };
    size_t begin = lexer->pos;
    char first = lexer->source[lexer->pos++];

    if (first != '\n' && first != '(' && first != ')') {
        enum sh_parse_result result = skip_line_continuations(lexer);

        if (result != SH_PARSE_OK)
            return result;
    }
    for (size_t i = 0; i < sizeof operators / sizeof *operators; i++) {
        if (operators[i].first != first)
            continue;
        if (operators[i].second == '\0')
            return add_token(lexer, operators[i].kind, begin);
        if (operators[i].second == lexer->source[lexer->pos]) {
            lexer->pos++;
            if (operators[i].kind == SH_HEREDOC
                && lexer->source[lexer->pos] == '-') {
                lexer->pos++;
                return add_token(lexer, SH_HEREDOC_STRIP, begin);
            }
            return add_token(lexer, operators[i].kind, begin);
        }
    }
    return stop_lexing(lexer, begin, SH_PARSE_SYNTAX);
}

static enum sh_parse_result take_next_token(struct lexer *lexer)
{
    for (;;) {
        enum sh_parse_result result = skip_line_continuations(lexer);
        size_t begin = lexer->pos;
        char c = lexer->source[begin];

        if (result != SH_PARSE_OK)
            return result;
        if (c == '\0')
            return add_token(lexer, SH_END, begin);
        if (c == ' ' || c == '\t') {
            lexer->pos++;
        } else if (c == '#') {
            lexer->pos += strcspn(lexer->source + begin, "\n");
        } else if (is_word_delimiter(c) && !is_at_process_substitution(lexer, c)) {
            return take_operator(lexer);
        } else {
            result = take_word(lexer, false);
            if (result != SH_PARSE_OK)
                return result;
            return add_token(lexer, SH_WORD, begin);
        }
    }
}

static enum sh_parse_result take_all_tokens(struct lexer *lexer)
{
    enum sh_parse_result result;

    do {
        result = take_next_token(lexer);
    } while (result == SH_PARSE_OK
        && lexer->out->items[lexer->out->count - 1].kind != SH_END);
    return result;
}

const char *sh_substitution_text_end(const char *source)
{
    struct lexer lexer = {.source = source};
    enum sh_parse_result result = take_dollar(&lexer);

    if (result == SH_PARSE_OK)
        result = take_word(&lexer, true);
    free_lexer(&lexer);
    if (result != SH_PARSE_OK || lexer.depth != 0)
        return NULL;
    return source + lexer.pos;
}

const char *sh_procsub_text_end(const char *source)
{
    struct lexer lexer = {.source = source};
    enum sh_parse_result result = take_bytes(&lexer, 1);

    if (result == SH_PARSE_OK)
        result = open_construct(&lexer, '(', 0);
    if (result == SH_PARSE_OK)
        result = take_word(&lexer, true);
    free_lexer(&lexer);
    if (result != SH_PARSE_OK || lexer.depth != 0)
        return NULL;
    return source + lexer.pos;
}

enum sh_parse_result sh_lex(const char *source, struct sh_tokens *out,
    size_t *error)
{
    struct lexer lexer = {.source = source, .out = out};
    enum sh_parse_result result;

    out->items = NULL;
    out->count = 0;
    result = take_all_tokens(&lexer);
    free_lexer(&lexer);
    if (result != SH_PARSE_OK) {
        sh_tokens_free(out);
        if (error)
            *error = lexer.error;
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
    struct lexer lexer = {.source = source, .out = &tokens};
    enum sh_parse_result result = take_next_token(&lexer);

    free_lexer(&lexer);
    if (result == SH_PARSE_OK) {
        *token = tokens.items[0];
        free(tokens.items);
    } else {
        sh_tokens_free(&tokens);
    }
    return result;
}
