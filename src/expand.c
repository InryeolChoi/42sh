#include "expansion.h"
#include "options.h"
#include "pathname.h"
#include "arithmetic.h"
#include "heredoc.h"
#include "procsub.h"
#include "quote.h"

#include <errno.h>
#include <fnmatch.h>
#include <inttypes.h>
#include <limits.h>
#include <pwd.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum origin {
    LITERAL,
    RESULT,
    QUOTED,
    EMPTY,
    BREAK,
    NOTHING
};

struct cell {
    char byte;
    enum origin origin;
};

struct cells {
    struct cell *items;
    size_t count;
    size_t capacity;
};

enum quoting { UNQUOTED, DOUBLE_QUOTED, HEREDOC_BODY, ARITHMETIC };

#define MAX_DEPTH 500
#define MAX_ARITHMETIC_DEPTH 100

struct expansion {
    const struct sh_state *state;
    struct sh_state *assignable;
    const char *input;
    int *status;
    struct cells cells;
    bool assignment;
    bool fields;
    unsigned skipping;
    unsigned depth;
};

static bool expand_text(struct expansion *expansion, enum quoting quoting, bool braced);

static char *expand_to_string(const struct sh_state *state,
    struct sh_state *assignable, const char *raw, enum quoting quoting,
    bool assignment, int *status, unsigned depth);

static bool print_expansion_error(const char *format, ...)
{
    va_list args;

    fputs("42sh: ", stderr);
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
    fputc('\n', stderr);
    return false;
}

static bool report_out_of_memory(void)
{
    return print_expansion_error("out of memory");
}

static bool reserve_items(void **items, size_t *capacity, size_t count, size_t extra,
    size_t size)
{
    size_t wanted = *capacity ? *capacity : 16;
    void *grown;

    if (extra <= *capacity - count)
        return true;
    while (wanted - count < extra) {
        if (wanted > SIZE_MAX / 2 / size)
            return report_out_of_memory();
        wanted *= 2;
    }
    grown = realloc(*items, wanted * size);
    if (!grown)
        return report_out_of_memory();
    *items = grown;
    *capacity = wanted;
    return true;
}

static bool append_text(struct expansion *expansion, const char *text, size_t length,
    enum origin origin)
{
    void *items = expansion->cells.items;

    if (expansion->skipping)
        return true;
    if (!reserve_items(&items, &expansion->cells.capacity, expansion->cells.count, length,
            sizeof *expansion->cells.items))
        return false;
    expansion->cells.items = items;
    for (size_t i = 0; i < length; i++)
        expansion->cells.items[expansion->cells.count++] = (struct cell){text[i], origin};
    return true;
}

static bool append_empty_field_marker(struct expansion *expansion)
{
    return append_text(expansion, "", 1, EMPTY);
}

static char *cells_to_text(const struct cell *cells, size_t count)
{
    char *text = malloc(count + 1);
    size_t length = 0;

    if (!text) {
        report_out_of_memory();
        return NULL;
    }
    for (size_t i = 0; i < count; i++) {
        if (cells[i].origin < EMPTY)
            text[length++] = cells[i].byte;
    }
    text[length] = '\0';
    return text;
}

static char *cells_to_pattern(const struct cell *cells, size_t count)
{
    char *text = count < SIZE_MAX / 2 ? malloc(count * 2 + 1) : NULL;
    char *escaped_pattern = text ? malloc(count * 2 + 1) : NULL;
    size_t length = 0;

    if (!escaped_pattern) {
        free(text);
        report_out_of_memory();
        return NULL;
    }
    for (size_t i = 0; i < count; i++) {
        if (cells[i].origin >= EMPTY)
            continue;
        if (cells[i].origin == QUOTED && cells[i].byte != '\0'
            && strchr("\\*?[]!^-:.=", cells[i].byte))
            text[length++] = '\\';
        text[length++] = cells[i].byte;
    }
    text[length] = '\0';
    sh_escape_unclosed_brackets(text, escaped_pattern);
    free(text);
    return escaped_pattern;
}

struct parameter {
    char *name;
    const char *value;
    char status[32];
    char *joined;
    char list;
};

static void free_parameter(struct parameter *parameter)
{
    free(parameter->name);
    free(parameter->joined);
}

static bool is_name_character(char c, bool first)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_'
        || (!first && c >= '0' && c <= '9');
}

static size_t parameter_length(const char *text)
{
    size_t length = 0;

    if (*text && strchr("?!#@*$-", *text))
        return 1;
    if (*text >= '0' && *text <= '9') {
        while (text[length] >= '0' && text[length] <= '9')
            length++;
        return length;
    }
    while (is_name_character(text[length], length == 0))
        length++;
    return length;
}

static char *join_positional_parameters(const struct sh_state *state, char list)
{
    char separator = ' ';
    size_t size = 1;
    size_t length = 0;
    char *text;

    if (list == '*')
        separator = *sh_var_value(state, "IFS", " ");
    for (size_t i = 0; i < state->params.count; i++)
        size += strlen(state->params.items[i]) + 1;
    text = malloc(size);
    if (!text)
        return NULL;
    for (size_t i = 0; i < state->params.count; i++) {
        size_t part = strlen(state->params.items[i]);

        if (i > 0 && separator)
            text[length++] = separator;
        memcpy(text + length, state->params.items[i], part);
        length += part;
    }
    text[length] = '\0';
    return text;
}

static bool look_up_special_parameter(const struct sh_state *state, struct parameter *parameter)
{
    const char *name = parameter->name;
    long number = -1;

    switch (*name) {
    case '?':
        number = state->last_status;
        break;
    case '#':
        number = (long)state->params.count;
        break;
    case '$':
        number = (long)state->pid;
        break;
    case '!':
        number = state->last_pid > 0 ? (long)state->last_pid : -1;
        break;
    case '-':
        sh_option_letters(state, parameter->status);
        parameter->value = parameter->status;
        break;
    case '@':
    case '*':
        parameter->list = *name;
        if (state->params.count == 0)
            break;
        parameter->joined = join_positional_parameters(state, *name);
        if (!parameter->joined)
            return report_out_of_memory();
        parameter->value = parameter->joined;
        break;
    default:
        errno = 0;
        number = strtol(name, NULL, 10);
        if (number == 0)
            parameter->value = state->name;
        else if (errno == 0 && (unsigned long)number <= state->params.count)
            parameter->value = state->params.items[number - 1];
        return true;
    }
    if (number >= 0) {
        snprintf(parameter->status, sizeof parameter->status, "%ld", number);
        parameter->value = parameter->status;
    }
    return true;
}

static bool read_parameter(struct expansion *expansion, struct parameter *parameter,
    size_t length)
{
    const struct sh_var *var;

    parameter->value = NULL;
    parameter->joined = NULL;
    parameter->list = '\0';
    parameter->name = malloc(length + 1);
    if (!parameter->name)
        return report_out_of_memory();
    memcpy(parameter->name, expansion->input, length);
    parameter->name[length] = '\0';
    expansion->input += length;
    if (!is_name_character(*parameter->name, true)) {
        bool ok = look_up_special_parameter(expansion->state, parameter);

        if (!ok)
            free_parameter(parameter);
        return ok;
    }
    var = sh_var_find(expansion->state, parameter->name);
    if (var && var->has_value) {
        parameter->value = var->value;
    } else if (!var && strcmp(parameter->name, "LINENO") == 0) {
        snprintf(parameter->status, sizeof parameter->status, "%zu",
            sh_line_number(expansion->state));
        parameter->value = parameter->status;
    }
    return true;
}

static enum origin result_origin(enum quoting quoting)
{
    if (quoting == UNQUOTED)
        return RESULT;
    return QUOTED;
}

static bool append_value(struct expansion *expansion, const char *value,
    enum quoting quoting)
{
    return !value || append_text(expansion, value, strlen(value), result_origin(quoting));
}

static bool check_parameter_is_set(const struct expansion *expansion,
    const struct parameter *parameter)
{
    if (parameter->value || parameter->list || expansion->skipping
        || !sh_option_on(expansion->state, SH_NOUNSET))
        return true;
    return print_expansion_error("%s: parameter not set", parameter->name);
}

static bool append_parameter(struct expansion *expansion, const struct parameter *parameter,
    enum quoting quoting)
{
    const struct sh_params *params = &expansion->state->params;
    bool quoted = quoting != UNQUOTED;
    bool ok = true;

    if (!check_parameter_is_set(expansion, parameter))
        return false;
    if (!parameter->list || !expansion->fields || (quoted && parameter->list == '*'))
        return append_value(expansion, parameter->value, quoting);
    if (quoted && params->count == 0)
        return append_text(expansion, "", 1, NOTHING);
    for (size_t i = 0; ok && i < params->count; i++) {
        ok = i == 0 || append_text(expansion, "", 1, BREAK);
        ok = ok && (!quoted || append_empty_field_marker(expansion));
        ok = ok && append_value(expansion, params->items[i], quoting);
    }
    return ok;
}

static bool skip_word(struct expansion *expansion, enum quoting quoting)
{
    bool ok;

    expansion->skipping++;
    ok = expand_text(expansion, quoting, true);
    expansion->skipping--;
    return ok;
}

static char *expand_word_separately(struct expansion *expansion, enum quoting quoting,
    char *(*convert)(const struct cell *, size_t))
{
    struct cells outer = expansion->cells;
    bool fields = expansion->fields;
    char *text = NULL;

    expansion->cells = (struct cells){0};
    expansion->fields = false;
    if (expand_text(expansion, quoting, true))
        text = convert(expansion->cells.items, expansion->cells.count);
    free(expansion->cells.items);
    expansion->cells = outer;
    expansion->fields = fields;
    return text;
}

static bool assign_default(struct expansion *expansion, const char *name,
    enum quoting quoting)
{
    char *value;
    bool ok;

    if (!sh_is_valid_name(name))
        return print_expansion_error("%s: cannot assign in this way", name);
    if (!expansion->assignable)
        return print_expansion_error("%s: cannot assign in this context", name);
    if (!sh_var_is_writable(expansion->state, name))
        return false;
    value = expand_word_separately(expansion, quoting, cells_to_text);
    if (!value)
        return false;
    ok = sh_var_set(expansion->assignable, name, value, false) || report_out_of_memory();
    ok = ok && append_value(expansion, value, quoting);
    free(value);
    return ok;
}

static bool report_unset_parameter(struct expansion *expansion, const char *name,
    enum quoting quoting, bool colon)
{
    char *message;

    if (*expansion->input == '}' && colon)
        return print_expansion_error("%s: parameter null or not set", name);
    if (*expansion->input == '}')
        return print_expansion_error("%s: parameter not set", name);
    message = expand_word_separately(expansion, quoting, cells_to_text);
    if (message)
        print_expansion_error("%s: %s", name, message);
    free(message);
    return false;
}

static bool expand_conditional(struct expansion *expansion,
    const struct parameter *parameter, enum quoting quoting)
{
    bool colon = *expansion->input == ':';
    bool present = parameter->value && (!colon || *parameter->value);
    char operator;

    expansion->input += colon;
    operator = *expansion->input++;
    if (operator == '+' && present)
        return expand_text(expansion, quoting, true);
    if (operator == '+')
        return skip_word(expansion, quoting);
    if (present || expansion->skipping)
        return append_parameter(expansion, parameter, quoting)
            && skip_word(expansion, quoting);
    if (operator == '-')
        return expand_text(expansion, quoting, true);
    if (operator == '=')
        return assign_default(expansion, parameter->name, quoting);
    return report_unset_parameter(expansion, parameter->name, quoting, colon);
}

static const char *remove_matching_end(char *value, const char *pattern, bool suffix,
    bool longest)
{
    size_t length = strlen(value);

    for (size_t i = 0; i <= length; i++) {
        size_t cut = i;
        char saved;
        bool match;

        if (longest != suffix)
            cut = length - i;
        saved = value[cut];
        if (suffix) {
            match = fnmatch(pattern, value + cut, 0) == 0;
            if (match)
                value[cut] = '\0';
        } else {
            value[cut] = '\0';
            match = fnmatch(pattern, value, 0) == 0;
            value[cut] = saved;
        }
        if (match && suffix)
            return value;
        if (match)
            return value + cut;
    }
    return value;
}

static bool expand_pattern_removal(struct expansion *expansion,
    const struct parameter *parameter, enum quoting quoting)
{
    char operator = *expansion->input++;
    bool longest = *expansion->input == operator;
    char *pattern;
    char *value;
    bool ok;

    expansion->input += longest;
    if (!check_parameter_is_set(expansion, parameter))
        return false;
    if (!parameter->value || expansion->skipping)
        return skip_word(expansion, UNQUOTED);
    value = strdup(parameter->value);
    if (!value)
        return report_out_of_memory();
    pattern = expand_word_separately(expansion, UNQUOTED, cells_to_pattern);
    ok = pattern && append_value(expansion,
        remove_matching_end(value, pattern, operator == '%', longest), quoting);
    free(pattern);
    free(value);
    return ok;
}

static bool expand_length(struct expansion *expansion, enum quoting quoting)
{
    struct parameter parameter;
    size_t length = 0;
    char text[32];
    bool ok;

    expansion->input++;
    if (!read_parameter(expansion, &parameter, parameter_length(expansion->input)))
        return false;
    if (parameter.list)
        length = expansion->state->params.count;
    else if (parameter.value)
        length = strlen(parameter.value);
    snprintf(text, sizeof text, "%zu", length);
    ok = check_parameter_is_set(expansion, &parameter) && append_value(expansion, text, quoting);
    free_parameter(&parameter);
    return ok;
}

static bool expand_parameter_operator(struct expansion *expansion,
    const struct parameter *parameter, enum quoting quoting)
{
    const char *operator = expansion->input;

    if (*operator == '}')
        return append_parameter(expansion, parameter, quoting);
    if (*operator == '%' || *operator == '#')
        return expand_pattern_removal(expansion, parameter, quoting);
    if (*operator == ':')
        operator++;
    if (*operator && strchr("-=?+", *operator))
        return expand_conditional(expansion, parameter, quoting);
    return print_expansion_error("${%s%.1s: bad substitution", parameter->name, expansion->input);
}

static bool expand_braced_parameter(struct expansion *expansion, enum quoting quoting)
{
    enum quoting inner = quoting == UNQUOTED ? UNQUOTED : DOUBLE_QUOTED;
    struct parameter parameter;
    bool ok;

    if (*expansion->input == '#' && parameter_length(expansion->input + 1) > 0) {
        ok = expand_length(expansion, inner);
    } else if (parameter_length(expansion->input) > 0) {
        if (!read_parameter(expansion, &parameter, parameter_length(expansion->input)))
            return false;
        ok = expand_parameter_operator(expansion, &parameter, inner);
        free_parameter(&parameter);
    } else {
        ok = print_expansion_error("${%.1s: bad substitution", expansion->input);
    }
    if (!ok)
        return false;
    if (*expansion->input == '\0')
        return print_expansion_error("${: missing }");
    if (*expansion->input != '}')
        return print_expansion_error("${: bad substitution");
    expansion->input++;
    return true;
}

static const char *home_directory(const struct sh_state *state,
    const char *user)
{
    const struct sh_var *home = sh_var_find(state, "HOME");
    const struct passwd *entry;

    if (!*user && home && home->has_value)
        return home->value;
    if (*user)
        entry = getpwnam(user);
    else
        entry = getpwuid(getuid());
    return entry ? entry->pw_dir : NULL;
}

static bool expand_tilde(struct expansion *expansion, bool braced, enum origin origin)
{
    const char *start = expansion->input + 1;
    const char *end = start;
    const char *home;
    char *user;
    bool ok = true;

    while (*end && *end != '/' && !(braced && *end == '}')
        && !(expansion->assignment && !braced && *end == ':')) {
        if (strchr("\\'\"$`", *end))
            end = NULL;
        if (!end)
            break;
        end++;
    }
    if (!end || expansion->skipping) {
        expansion->input++;
        return append_text(expansion, "~", 1, origin);
    }
    user = strndup(start, (size_t)(end - start));
    if (!user)
        return report_out_of_memory();
    home = home_directory(expansion->state, user);
    if (home) {
        ok = append_text(expansion, home, strlen(home), QUOTED);
        expansion->input = end;
    } else {
        ok = append_text(expansion, "~", 1, origin);
        expansion->input++;
    }
    free(user);
    return ok;
}

static bool is_at_command_substitution(const char *text)
{
    return *text == '`' || (text[0] == '$' && text[1] == '(' && text[2] != '(');
}

static bool skip_substitution(struct expansion *expansion)
{
    const char *end = expansion->input;

    if (*end == '$') {
        end = sh_substitution_text_end(end);
    } else {
        for (end++; *end && *end != '`'; end++)
            end += *end == '\\' && end[1];
        end = *end ? end + 1 : NULL;
    }
    if (!end)
        return print_expansion_error("command substitution failed");
    expansion->input = end;
    return true;
}

static bool is_at_arithmetic(const char *text)
{
    return text[0] == '$' && text[1] == '(' && text[2] == '(';
}

static const char *find_closing_parenthesis(const char *text)
{
    unsigned depth = 0;
    const char *at = text;

    while (*at) {
        if (*at == '\\' && at[1]) {
            at += 2;
            continue;
        }
        if (*at == '\'') {
            const char *end = strchr(at + 1, '\'');

            if (!end)
                return NULL;
            at = end + 1;
            continue;
        }
        if (*at == '"') {
            at++;
            while (*at && *at != '"') {
                if (*at == '\\' && at[1])
                    at++;
                at++;
            }
            if (!*at)
                return NULL;
            at++;
            continue;
        }
        if (*at == '`') {
            const char *end = strchr(at + 1, '`');

            if (!end)
                return NULL;
            at = end + 1;
            continue;
        }
        if (*at == '$' && at[1] == '(') {
            const char *end = sh_substitution_text_end(at);

            if (!end)
                return NULL;
            at = end;
            continue;
        }
        if (*at == '(') {
            depth++;
        } else if (*at == ')') {
            if (depth == 0)
                return NULL;
            depth--;
            if (depth == 0)
                return at;
        }
        at++;
    }
    return NULL;
}

static bool expand_ambiguous_command_substitution(struct expansion *expansion, const char *end,
    enum quoting quoting)
{
    size_t length = (size_t)(end - expansion->input) - 3;
    char *raw = malloc(length + 4);
    const char *pointer;
    char *output;
    bool ok;

    if (!raw)
        return report_out_of_memory();
    memcpy(raw, "$(", 2);
    memcpy(raw + 2, expansion->input + 2, length);
    memcpy(raw + 2 + length, ")", 2);
    pointer = raw;
    output = sh_capture_substitution(expansion->state, &pointer, expansion->status);
    free(raw);
    if (!output)
        return print_expansion_error("command substitution failed");
    ok = append_value(expansion, output, quoting);
    free(output);
    expansion->input = end;
    return ok;
}

static bool expand_arithmetic(struct expansion *expansion, enum quoting quoting)
{
    const char *end = sh_substitution_text_end(expansion->input);
    const char *close;
    char *raw = NULL;
    char *expression = NULL;
    char text[32];
    intmax_t value = 0;
    const char *error = NULL;
    bool ok;

    if (!end)
        return print_expansion_error("unterminated arithmetic expansion");
    if (end - expansion->input < 5)
        return print_expansion_error("unterminated arithmetic expansion");
    if (expansion->depth >= MAX_ARITHMETIC_DEPTH)
        return print_expansion_error("expansion nested too deeply");
    if (expansion->skipping) {
        expansion->input = end;
        return true;
    }
    close = find_closing_parenthesis(expansion->input + 2);
    if (!close || close != end - 2)
        return expand_ambiguous_command_substitution(expansion, end, quoting);
    raw = strndup(expansion->input + 3, (size_t)(end - expansion->input) - 5);
    if (!raw)
        return report_out_of_memory();
    expression = expand_to_string(expansion->state, expansion->assignable, raw, ARITHMETIC,
        false, expansion->status, expansion->depth);
    free(raw);
    if (!expression)
        return false;
    ok = sh_evaluate_arithmetic(expansion->state, expansion->assignable, expression, &value,
        &error);
    free(expression);
    if (!ok)
        return print_expansion_error("arithmetic: %s", error ? error : "syntax error");
    snprintf(text, sizeof text, "%" PRIdMAX, value);
    expansion->input = end;
    return append_text(expansion, text, strlen(text), result_origin(quoting));
}

static bool expand_command_substitution(struct expansion *expansion, enum quoting quoting)
{
    char *output;
    bool ok;

    if (expansion->skipping)
        return skip_substitution(expansion);
    output = sh_capture_substitution(expansion->state, &expansion->input, expansion->status);
    if (!output)
        return print_expansion_error("command substitution failed");
    ok = append_value(expansion, output, quoting);
    free(output);
    return ok;
}

static bool expand_process_substitution(struct expansion *expansion, bool output)
{
    const char *end = sh_procsub_text_end(expansion->input);
    char *list;
    char *path;
    bool ok;

    if (!end)
        return print_expansion_error("unterminated process substitution");
    if (expansion->skipping) {
        expansion->input = end;
        return true;
    }
    list = strndup(expansion->input + 2, (size_t)(end - expansion->input) - 3);
    if (!list)
        return report_out_of_memory();
    path = sh_procsub_create(expansion->state, list, output);
    free(list);
    if (!path)
        return print_expansion_error("process substitution failed");
    ok = append_text(expansion, path, strlen(path), QUOTED);
    free(path);
    expansion->input = end;
    return ok;
}

static bool expand_dollar(struct expansion *expansion, enum quoting quoting,
    enum origin origin)
{
    struct parameter parameter;
    size_t length;
    bool ok;

    expansion->input++;
    if (*expansion->input == '{') {
        expansion->input++;
        return expand_braced_parameter(expansion, quoting);
    }
    length = parameter_length(expansion->input);
    if (length == 0)
        return append_text(expansion, "$", 1, origin);
    if (*expansion->input >= '0' && *expansion->input <= '9')
        length = 1;
    if (!read_parameter(expansion, &parameter, length))
        return false;
    ok = append_parameter(expansion, &parameter, quoting);
    free_parameter(&parameter);
    return ok;
}

static bool expand_backslash(struct expansion *expansion, enum quoting quoting,
    bool braced, enum origin origin)
{
    char next = expansion->input[1];
    bool escapes = next != '\0';

    if (quoting == DOUBLE_QUOTED)
        escapes = next && (strchr("$`\"\\\n", next) || (braced && next == '}'));
    else if (quoting == HEREDOC_BODY)
        escapes = next && strchr("$`\\\n", next);
    if (!escapes) {
        expansion->input++;
        return append_text(expansion, "\\", 1, origin);
    }
    expansion->input += 2;
    return next == '\n' || append_text(expansion, &next, 1, QUOTED);
}

static bool expand_single_quotes(struct expansion *expansion)
{
    const char *start = expansion->input + 1;
    const char *end = strchr(start, '\'');

    if (!end)
        return print_expansion_error("unterminated quote");
    expansion->input = end + 1;
    return append_empty_field_marker(expansion)
        && append_text(expansion, start, (size_t)(end - start), QUOTED);
}

static bool expand_dollar_quotes(struct expansion *expansion)
{
    char byte;

    expansion->input += 2;
    if (!append_empty_field_marker(expansion))
        return false;
    while (sh_dollar_quote_next(&expansion->input, &byte)) {
        if (!append_text(expansion, &byte, 1, QUOTED))
            return false;
    }
    if (!*expansion->input)
        return print_expansion_error("unterminated quote");
    expansion->input++;
    return true;
}

static bool expand_double_quotes(struct expansion *expansion)
{
    expansion->input++;
    if (!append_empty_field_marker(expansion) || !expand_text(expansion, DOUBLE_QUOTED, false))
        return false;
    if (*expansion->input != '"')
        return print_expansion_error("unterminated quote");
    expansion->input++;
    return true;
}

static bool expand_text(struct expansion *expansion, enum quoting quoting, bool braced)
{
    enum origin origin = QUOTED;
    bool tilde = quoting == UNQUOTED;
    bool ok = true;

    if (quoting == UNQUOTED && braced)
        origin = RESULT;
    else if (quoting == UNQUOTED)
        origin = LITERAL;
    if (expansion->depth == MAX_DEPTH)
        return print_expansion_error("expansion nested too deeply");
    expansion->depth++;
    while (ok && *expansion->input) {
        char c = *expansion->input;
        bool tilde_here = tilde;

        tilde = false;
        if (braced && c == '}')
            break;
        if (c == '"' && quoting == DOUBLE_QUOTED && !braced)
            break;
        if (c == '\\') {
            ok = expand_backslash(expansion, quoting, braced, origin);
        } else if (is_at_arithmetic(expansion->input)) {
            ok = expand_arithmetic(expansion, quoting);
        } else if (is_at_command_substitution(expansion->input)) {
            ok = expand_command_substitution(expansion, quoting);
        } else if (c == '$' && expansion->input[1] == '\'' && quoting == UNQUOTED) {
            ok = expand_dollar_quotes(expansion);
        } else if (c == '$') {
            ok = expand_dollar(expansion, quoting, origin);
        } else if (c == '\'' && quoting == UNQUOTED) {
            ok = expand_single_quotes(expansion);
        } else if (c == '"' && quoting != HEREDOC_BODY) {
            ok = expand_double_quotes(expansion);
        } else if (quoting == UNQUOTED && (c == '<' || c == '>')
            && expansion->input[1] == '(') {
            ok = expand_process_substitution(expansion, c == '>');
        } else if (c == '~' && tilde_here) {
            ok = expand_tilde(expansion, braced, origin);
        } else {
            ok = append_text(expansion, expansion->input++, 1, origin);
            tilde = c == ':' && expansion->assignment && !braced
                && quoting == UNQUOTED;
        }
    }
    expansion->depth--;
    return ok;
}

static char *expand_to_string(const struct sh_state *state,
    struct sh_state *assignable, const char *raw, enum quoting quoting,
    bool assignment, int *status, unsigned depth)
{
    struct expansion expansion = {.state = state, .assignable = assignable,
        .input = raw, .assignment = assignment, .status = status,
        .depth = depth};
    char *text = NULL;

    if (expand_text(&expansion, quoting, false))
        text = cells_to_text(expansion.cells.items, expansion.cells.count);
    free(expansion.cells.items);
    return text;
}

char *sh_expand_word(const struct sh_state *state, const char *raw)
{
    return expand_to_string(state, NULL, raw, UNQUOTED, false, NULL, 0);
}

char *sh_expand_pattern(struct sh_state *state, const char *raw)
{
    struct expansion expansion = {.state = state, .assignable = state, .input = raw};
    char *pattern = NULL;

    if (expand_text(&expansion, UNQUOTED, false))
        pattern = cells_to_pattern(expansion.cells.items, expansion.cells.count);
    free(expansion.cells.items);
    return pattern;
}

char *sh_expand_heredoc(struct sh_state *state, const char *source)
{
    return expand_to_string(state, state, source, HEREDOC_BODY, false, NULL,
        0);
}

char *sh_expand_string(struct sh_state *state, const char *raw)
{
    return expand_to_string(state, state, raw, UNQUOTED, false, NULL, 0);
}

char *sh_expand_assignment(struct sh_state *state, const char *raw,
    int *status)
{
    return expand_to_string(state, state, raw, UNQUOTED, true, status, 0);
}

static bool add_field(struct sh_fields *fields, char *text)
{
    void *items = fields->items;

    if (!text)
        return false;
    if (!reserve_items(&items, &fields->capacity, fields->count, 2,
            sizeof *fields->items)) {
        free(text);
        return false;
    }
    fields->items = items;
    fields->items[fields->count++] = text;
    fields->items[fields->count] = NULL;
    return true;
}

void sh_fields_destroy(struct sh_fields *fields)
{
    for (size_t i = 0; i < fields->count; i++)
        free(fields->items[i]);
    free(fields->items);
    *fields = (struct sh_fields){0};
}

static bool has_active_pattern(const struct cell *cells, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        if (cells[i].origin >= QUOTED)
            continue;
        if (cells[i].byte == '\\')
            i++;
        else if (strchr("*?[", cells[i].byte))
            return true;
    }
    return false;
}

static bool expand_pathnames(struct sh_fields *fields, const char *pattern,
    bool *matched)
{
    struct sh_pathnames found;
    bool ok = sh_pathnames_find(pattern, &found) || report_out_of_memory();

    *matched = found.count > 0;
    for (size_t i = 0; ok && i < found.count; i++) {
        char *path = strdup(found.items[i]);

        ok = path ? add_field(fields, path) : report_out_of_memory();
    }
    sh_pathnames_destroy(&found);
    return ok;
}

static bool is_empty_parameter_list(const struct cell *cells, size_t count)
{
    bool nothing = false;

    for (size_t i = 0; i < count; i++) {
        if (cells[i].origin < EMPTY)
            return false;
        nothing = nothing || cells[i].origin == NOTHING;
    }
    return nothing;
}

static bool finish_field(struct sh_fields *fields, const struct cell *cells,
    size_t count, bool pathnames)
{
    if (is_empty_parameter_list(cells, count))
        return true;
    if (pathnames && has_active_pattern(cells, count)) {
        char *pattern = cells_to_pattern(cells, count);
        bool matched = false;
        bool ok = pattern && expand_pathnames(fields, pattern, &matched);

        free(pattern);
        if (!ok || matched)
            return ok;
    }
    return add_field(fields, cells_to_text(cells, count));
}

static bool is_separator(const struct cell *cell, const char *separators)
{
    return cell->origin == RESULT && cell->byte
        && strchr(separators, cell->byte);
}

static bool split_fields(struct sh_fields *fields, const struct cells *cells,
    const char *separators, bool pathnames)
{
    size_t start = 0;
    bool open = false;
    bool absorbed = false;

    for (size_t i = 0; i < cells->count; i++) {
        const struct cell *cell = &cells->items[i];
        bool space;

        if (cell->origin == BREAK) {
            if (open && !finish_field(fields, cells->items + start, i - start, pathnames))
                return false;
            open = false;
            absorbed = false;
            continue;
        }
        if (!is_separator(cell, separators)) {
            if (!open)
                start = i;
            open = true;
            absorbed = false;
            continue;
        }
        space = strchr(" \t\n", cell->byte) != NULL;
        if (open || (!space && !absorbed)) {
            size_t length = 0;

            if (open)
                length = i - start;
            if (!finish_field(fields, cells->items + start, length, pathnames))
                return false;
            absorbed = space;
        } else if (!space) {
            absorbed = false;
        }
        open = false;
    }
    return !open || finish_field(fields, cells->items + start,
        cells->count - start, pathnames);
}

bool sh_expand_fields(struct sh_state *state, const char *raw,
    struct sh_fields *fields, int *status)
{
    struct expansion expansion = {.state = state, .assignable = state, .input = raw,
        .status = status, .fields = true};
    bool ok = expand_text(&expansion, UNQUOTED, false);

    if (ok)
        ok = split_fields(fields, &expansion.cells, sh_var_value(state, "IFS", " \t\n"),
            !sh_option_on(state, SH_NOGLOB));
    free(expansion.cells.items);
    return ok;
}

bool sh_expand_declaration(struct sh_state *state, const char *raw,
    struct sh_fields *fields)
{
    size_t prefix = (size_t)(strchr(raw, '=') - raw) + 1;
    char *value = sh_expand_assignment(state, raw + prefix, NULL);
    size_t size;
    char *text = NULL;

    if (!value)
        return false;
    size = strlen(value) + 1;
    if (size <= SIZE_MAX - prefix)
        text = malloc(prefix + size);
    if (text) {
        memcpy(text, raw, prefix);
        memcpy(text + prefix, value, size);
    }
    free(value);
    if (!text)
        return report_out_of_memory();
    return add_field(fields, text);
}
