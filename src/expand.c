#include "shell.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

struct buffer {
    char *data;
    size_t used;
    size_t capacity;
};

static bool append(struct buffer *buffer, const char *source, size_t length)
{
    size_t capacity;
    char *data;

    if (length >= SIZE_MAX - buffer->used)
        return false;
    if (buffer->used + length + 1 > buffer->capacity) {
        capacity = buffer->used + length + 1;
        if (capacity <= SIZE_MAX / 2)
            capacity *= 2;
        data = realloc(buffer->data, capacity);
        if (!data)
            return false;
        buffer->data = data;
        buffer->capacity = capacity;
    }
    memcpy(buffer->data + buffer->used, source, length);
    buffer->used += length;
    buffer->data[buffer->used] = '\0';
    return true;
}

static bool parameter_char(unsigned char c, bool first)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
        || c == '_' || (!first && c >= '0' && c <= '9');
}

static bool value(struct buffer *output, const struct sh_state *state,
                  const char *start, size_t length)
{
    char status[32];
    char *name;
    const struct sh_var *var;

    if (length == 1 && *start == '?') {
        int written = snprintf(status, sizeof(status), "%d", state->last_status);
        return written >= 0 && (size_t)written < sizeof(status)
            && append(output, status, (size_t)written);
    }
    name = strndup(start, length);
    if (!name)
        return false;
    var = sh_var_find(state, name);
    free(name);
    return !var || append(output, var->value, strlen(var->value));
}

static bool expand_parameter(struct buffer *output, const struct sh_state *state,
                             const char **input)
{
    const char *start = *input + 1;
    const char *end = start;

    if (*start == '{') {
        start++;
        end = strchr(start, '}');
        if (!end)
            return false;
        *input = end + 1;
    } else if (*start == '?') {
        end = start + 1;
        *input = end;
    } else if (parameter_char((unsigned char)*start, true)) {
        end++;
        while (parameter_char((unsigned char)*end, false))
            end++;
        *input = end;
    } else {
        (*input)++;
        return append(output, "$", 1);
    }
    return value(output, state, start, (size_t)(end - start));
}

static bool is_substitution(const char *text)
{
    return *text == '`' || (text[0] == '$' && text[1] == '(' && text[2] != '(');
}

static bool append_capture(struct buffer *output, const struct sh_state *state,
                           const char **raw, int *status)
{
    char *capture = sh_capture_expansion(state, raw, status);
    bool ok = capture && append(output, capture, strlen(capture));

    free(capture);
    return ok;
}

char *sh_expand_assignment_word(const struct sh_state *state, const char *raw, int *status)
{
    struct buffer output = {0};
    char quote = '\0';

    if (!append(&output, "", 0))
        return NULL;
    while (*raw) {
        if (*raw == quote && quote) {
            quote = '\0';
            raw++;
        } else if (!quote && (*raw == '\'' || *raw == '"')) {
            quote = *raw++;
        } else if (quote != '\'' && *raw == '\\' && raw[1]
                   && (quote != '"' || strchr("$`\"\\\n", raw[1]))) {
            raw++;
            if (*raw != '\n' && !append(&output, raw, 1))
                goto failure;
            raw++;
        } else if (quote != '\'' && is_substitution(raw)) {
            if (!append_capture(&output, state, &raw, status))
                goto failure;
        } else if (quote != '\'' && *raw == '$') {
            if (!expand_parameter(&output, state, &raw))
                goto failure;
        } else if (!append(&output, raw++, 1)) {
            free(output.data);
            return NULL;
        }
    }
    if (quote)
        goto failure;
    return output.data;

failure:
    free(output.data);
    return NULL;
}

char *sh_expand_word(const struct sh_state *state, const char *raw)
{
    return sh_expand_assignment_word(state, raw, NULL);
}

char *sh_expand_heredoc(const struct sh_state *state, const char *source)
{
    struct buffer output = {0};

    if (!append(&output, "", 0))
        return NULL;
    while (*source) {
        if (*source == '\\' && source[1] && strchr("$`\\\n", source[1])) {
            source++;
            if (*source != '\n' && !append(&output, source, 1))
                goto failure;
            source++;
        } else if (is_substitution(source)) {
            if (!append_capture(&output, state, &source, NULL))
                goto failure;
        } else if (*source == '$') {
            if (!expand_parameter(&output, state, &source))
                goto failure;
        } else if (!append(&output, source++, 1)) {
            goto failure;
        }
    }
    return output.data;

failure:
    free(output.data);
    return NULL;
}
