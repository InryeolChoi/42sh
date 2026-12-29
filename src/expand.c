#include "expansion.h"
#include "options.h"
#include "arithmetic.h"
#include "heredoc.h"
#include "procsub.h"

#include <errno.h>
#include <fnmatch.h>
#include <glob.h>
#include <inttypes.h>
#include <limits.h>
#include <pwd.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/*
 * Layers, each reading only the result of the one before:
 *   scan_text        raw word -> cells, removing quotes and expanding
 *   split_fields     cells -> ranges of cells, by IFS
 *   make_pattern     cells -> pattern text with inactive bytes escaped
 *   expand_pathnames pattern -> pathnames
 */

/* Where a byte came from decides what may still happen to it. */
enum origin {
    LITERAL, /* Unquoted in the word itself: can be a pattern. */
    RESULT,  /* From an unquoted expansion: can also be split. */
    QUOTED,  /* Stands for itself. */
    EMPTY,   /* No byte, but quotes were here, so the field exists. */
    BREAK,   /* No byte. The field ends here, whatever is quoted. */
    NOTHING  /* No byte, for a "$@" without any: quotes make no field. */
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

/* Bounds the C stack used by ${a:-${b:-...}}. */
#define MAX_DEPTH 500
/* Lower, as each level of $((...)) scans all of the text inside it again. */
#define MAX_ARITHMETIC_DEPTH 100

struct expansion {
    const struct sh_state *state;
    struct sh_state *assignable; /* The same state, or null if read-only. */
    const char *input;
    int *status; /* For that of the last command substitution, or null. */
    struct cells cells;
    bool assignment; /* A tilde may follow an unquoted colon. */
    bool fields; /* The result is split, so $@ can make several. */
    unsigned skipping; /* Parsing a word whose value is not needed. */
    unsigned depth;
};

static bool scan_text(struct expansion *ex, enum quoting quoting, bool braced);

static char *expand_to_string(const struct sh_state *state,
    struct sh_state *assignable, const char *raw, enum quoting quoting,
    bool assignment, int *status, unsigned depth);

static bool fail(const char *format, ...)
{
    va_list args;

    fputs("42sh: ", stderr);
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
    fputc('\n', stderr);
    return false;
}

static bool out_of_memory(void)
{
    return fail("out of memory");
}

/* Cells */

/* Ensure room for extra more elements in a growing array. */
static bool reserve(void **items, size_t *capacity, size_t count, size_t extra,
    size_t size)
{
    size_t wanted = *capacity ? *capacity : 16;
    void *grown;

    if (extra <= *capacity - count)
        return true;
    while (wanted - count < extra) {
        if (wanted > SIZE_MAX / 2 / size)
            return out_of_memory();
        wanted *= 2;
    }
    grown = realloc(*items, wanted * size);
    if (!grown)
        return out_of_memory();
    *items = grown;
    *capacity = wanted;
    return true;
}

static bool append(struct expansion *ex, const char *text, size_t length,
    enum origin origin)
{
    void *items = ex->cells.items;

    if (ex->skipping)
        return true;
    if (!reserve(&items, &ex->cells.capacity, ex->cells.count, length,
            sizeof *ex->cells.items))
        return false;
    ex->cells.items = items;
    for (size_t i = 0; i < length; i++)
        ex->cells.items[ex->cells.count++] = (struct cell){text[i], origin};
    return true;
}

static bool append_empty(struct expansion *ex)
{
    return append(ex, "", 1, EMPTY);
}

static char *cells_to_string(const struct cell *cells, size_t count)
{
    char *text = malloc(count + 1);
    size_t length = 0;

    if (!text) {
        out_of_memory();
        return NULL;
    }
    for (size_t i = 0; i < count; i++) {
        if (cells[i].origin < EMPTY)
            text[length++] = cells[i].byte;
    }
    text[length] = '\0';
    return text;
}

/* Pattern text for fnmatch and glob, where only unquoted bytes are special. */
static char *make_pattern(const struct cell *cells, size_t count)
{
    char *text = count < SIZE_MAX / 2 ? malloc(count * 2 + 1) : NULL;
    size_t length = 0;

    if (!text) {
        out_of_memory();
        return NULL;
    }
    for (size_t i = 0; i < count; i++) {
        if (cells[i].origin >= EMPTY)
            continue;
        /* The last three only matter inside brackets. */
        if (cells[i].origin == QUOTED && cells[i].byte != '\0'
            && strchr("\\*?[]!^-", cells[i].byte))
            text[length++] = '\\';
        text[length++] = cells[i].byte;
    }
    text[length] = '\0';
    return text;
}

/* Parameters */

struct parameter {
    char *name;
    const char *value; /* Null if unset. May point to a member or a variable. */
    char status[32]; /* Also holds the letters of $-. */
    char *joined;
    char list; /* '@' or '*' for all positional parameters. */
};

static void free_parameter(struct parameter *parameter)
{
    free(parameter->name);
    free(parameter->joined);
}

static bool name_char(char c, bool first)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_'
        || (!first && c >= '0' && c <= '9');
}

/* Length of the parameter name at text, or 0 if there is none. */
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
    while (name_char(text[length], length == 0))
        length++;
    return length;
}

/* The positional parameters in one string, as for "$*". */
static char *join_params(const struct sh_state *state, char list)
{
    const struct sh_var *ifs = sh_var_find(state, "IFS");
    char separator = list == '*' && ifs && ifs->has_value ? *ifs->value : ' ';
    size_t size = 1;
    size_t length = 0;
    char *text;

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

/* The parameters that are no variables. False if out of memory. */
static bool special_value(const struct sh_state *state, struct parameter *parameter)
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
        parameter->joined = join_params(state, *name);
        if (!parameter->joined)
            return out_of_memory();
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

/*
 * Take a name of the given length from the input and look it up. The caller frees
 * the parameter after success.
 */
static bool read_parameter(struct expansion *ex, struct parameter *parameter,
    size_t length)
{
    const struct sh_var *var;

    parameter->value = NULL;
    parameter->joined = NULL;
    parameter->list = '\0';
    parameter->name = malloc(length + 1);
    if (!parameter->name)
        return out_of_memory();
    memcpy(parameter->name, ex->input, length);
    parameter->name[length] = '\0';
    ex->input += length;
    if (!name_char(*parameter->name, true)) {
        bool ok = special_value(ex->state, parameter);

        if (!ok)
            free_parameter(parameter);
        return ok;
    }
    var = sh_var_find(ex->state, parameter->name);
    if (var && var->has_value) {
        parameter->value = var->value;
    } else if (!var && strcmp(parameter->name, "LINENO") == 0) {
        snprintf(parameter->status, sizeof parameter->status, "%zu", sh_line_number(ex->state));
        parameter->value = parameter->status;
    }
    return true;
}

static bool append_value(struct expansion *ex, const char *value,
    enum quoting quoting)
{
    return !value || append(ex, value, strlen(value),
        quoting == UNQUOTED ? RESULT : QUOTED);
}

/* With nounset, using an unset parameter is an error. */
static bool is_set(const struct expansion *ex, const struct parameter *parameter)
{
    if (parameter->value || parameter->list || ex->skipping
        || !sh_option_on(ex->state, SH_NOUNSET))
        return true;
    return fail("%s: parameter not set", parameter->name);
}

/* Each positional parameter becomes a field of its own where that is possible. */
static bool append_parameter(struct expansion *ex, const struct parameter *parameter,
    enum quoting quoting)
{
    const struct sh_params *params = &ex->state->params;
    bool quoted = quoting != UNQUOTED;
    bool ok = true;

    if (!is_set(ex, parameter))
        return false;
    if (!parameter->list || !ex->fields || (quoted && parameter->list == '*'))
        return append_value(ex, parameter->value, quoting);
    if (quoted && params->count == 0)
        return append(ex, "", 1, NOTHING);
    for (size_t i = 0; ok && i < params->count; i++) {
        ok = i == 0 || append(ex, "", 1, BREAK);
        ok = ok && (!quoted || append_empty(ex));
        ok = ok && append_value(ex, params->items[i], quoting);
    }
    return ok;
}

static bool skip_word(struct expansion *ex, enum quoting quoting)
{
    bool ok;

    ex->skipping++;
    ok = scan_text(ex, quoting, true);
    ex->skipping--;
    return ok;
}

/* Expand the word up to } on its own, as a string or as a pattern. */
static char *separate_word(struct expansion *ex, enum quoting quoting,
    char *(*convert)(const struct cell *, size_t))
{
    struct cells outer = ex->cells;
    bool fields = ex->fields;
    char *text = NULL;

    ex->cells = (struct cells){0};
    ex->fields = false;
    if (scan_text(ex, quoting, true))
        text = convert(ex->cells.items, ex->cells.count);
    free(ex->cells.items);
    ex->cells = outer;
    ex->fields = fields;
    return text;
}

static bool assign_default(struct expansion *ex, const char *name,
    enum quoting quoting)
{
    char *value;
    bool ok;

    if (!sh_name_valid(name))
        return fail("%s: cannot assign in this way", name);
    if (!ex->assignable)
        return fail("%s: cannot assign in this context", name);
    if (!sh_var_writable(ex->state, name))
        return false;
    value = separate_word(ex, quoting, cells_to_string);
    if (!value)
        return false;
    ok = sh_var_set(ex->assignable, name, value, false) || out_of_memory();
    ok = ok && append_value(ex, value, quoting);
    free(value);
    return ok;
}

static bool report_unset(struct expansion *ex, const char *name,
    enum quoting quoting, bool colon)
{
    char *message;

    if (*ex->input == '}')
        return fail("%s: parameter %snot set", name, colon ? "null or " : "");
    message = separate_word(ex, quoting, cells_to_string);
    if (message)
        fail("%s: %s", name, message);
    free(message);
    return false;
}

/* The forms - = ? + with or without a colon. The input is at the operator. */
static bool expand_conditional(struct expansion *ex,
    const struct parameter *parameter, enum quoting quoting)
{
    bool colon = *ex->input == ':';
    bool present = parameter->value && (!colon || *parameter->value);
    char operator;

    ex->input += colon;
    operator = *ex->input++;
    if (operator == '+')
        return present ? scan_text(ex, quoting, true) : skip_word(ex, quoting);
    if (present || ex->skipping)
        return append_parameter(ex, parameter, quoting)
            && skip_word(ex, quoting);
    if (operator == '-')
        return scan_text(ex, quoting, true);
    if (operator == '=')
        return assign_default(ex, parameter->name, quoting);
    return report_unset(ex, parameter->name, quoting, colon);
}

/* Keep what is left of value after removing the matching end. Edits value. */
static const char *trim(char *value, const char *pattern, bool suffix,
    bool longest)
{
    size_t length = strlen(value);

    for (size_t i = 0; i <= length; i++) {
        /* Shortest first counts up the removed part, longest first down. */
        size_t removed = longest ? length - i : i;
        size_t cut = suffix ? length - removed : removed;
        char saved = value[cut];
        bool match;

        if (suffix) {
            match = fnmatch(pattern, value + cut, 0) == 0;
            if (match)
                value[cut] = '\0';
        } else {
            value[cut] = '\0';
            match = fnmatch(pattern, value, 0) == 0;
            value[cut] = saved;
        }
        if (match)
            return suffix ? value : value + cut;
    }
    return value;
}

/* The forms % %% # ##. The input is at the operator. */
static bool expand_trimmed(struct expansion *ex,
    const struct parameter *parameter, enum quoting quoting)
{
    char operator = *ex->input++;
    bool longest = *ex->input == operator;
    char *pattern;
    char *value;
    bool ok;

    ex->input += longest;
    if (!is_set(ex, parameter))
        return false;
    if (!parameter->value || ex->skipping)
        return skip_word(ex, UNQUOTED);
    /* The pattern might assign to the variable that owns the value. */
    value = strdup(parameter->value);
    if (!value)
        return out_of_memory();
    /* Quotes around the expansion do not quote the pattern. */
    pattern = separate_word(ex, UNQUOTED, make_pattern);
    ok = pattern && append_value(ex,
        trim(value, pattern, operator == '%', longest), quoting);
    free(pattern);
    free(value);
    return ok;
}

static bool expand_length(struct expansion *ex, enum quoting quoting)
{
    struct parameter parameter;
    char length[32];
    bool ok;

    ex->input++;
    if (!read_parameter(ex, &parameter, parameter_length(ex->input)))
        return false;
    snprintf(length, sizeof length, "%zu",
        parameter.list ? ex->state->params.count
                       : parameter.value ? strlen(parameter.value) : (size_t)0);
    ok = is_set(ex, &parameter) && append_value(ex, length, quoting);
    free_parameter(&parameter);
    return ok;
}

static bool expand_operator(struct expansion *ex,
    const struct parameter *parameter, enum quoting quoting)
{
    const char *operator = ex->input;

    if (*operator == '}')
        return append_parameter(ex, parameter, quoting);
    if (*operator == '%' || *operator == '#')
        return expand_trimmed(ex, parameter, quoting);
    if (*operator == ':')
        operator++;
    if (*operator && strchr("-=?+", *operator))
        return expand_conditional(ex, parameter, quoting);
    return fail("${%s%.1s: bad substitution", parameter->name, ex->input);
}

/* The input is after ${. */
static bool expand_braced(struct expansion *ex, enum quoting quoting)
{
    /* A here-document body has no quotes, but a word within ${} does. */
    enum quoting inner = quoting == UNQUOTED ? UNQUOTED : DOUBLE_QUOTED;
    struct parameter parameter;
    bool ok;

    /* "${#}" is the number of parameters, and so is it in "${#:-word}". */
    if (*ex->input == '#' && parameter_length(ex->input + 1) > 0) {
        ok = expand_length(ex, inner);
    } else if (parameter_length(ex->input) > 0) {
        if (!read_parameter(ex, &parameter, parameter_length(ex->input)))
            return false;
        ok = expand_operator(ex, &parameter, inner);
        free_parameter(&parameter);
    } else {
        ok = fail("${%.1s: bad substitution", ex->input);
    }
    if (!ok)
        return false;
    if (*ex->input != '}')
        return fail("${: %s", *ex->input ? "bad substitution" : "missing }");
    ex->input++;
    return true;
}

/* Tilde */

static const char *home_directory(const struct sh_state *state,
    const char *user)
{
    const struct sh_var *home = sh_var_find(state, "HOME");
    const struct passwd *entry;

    if (!*user && home && home->has_value)
        return home->value;
    entry = *user ? getpwnam(user) : getpwuid(getuid());
    return entry ? entry->pw_dir : NULL;
}

/* The input is at an unquoted ~. An unusable prefix stays as it is. */
static bool expand_tilde(struct expansion *ex, bool braced, enum origin origin)
{
    const char *start = ex->input + 1;
    const char *end = start;
    const char *home;
    char *user;
    bool ok = true;

    while (*end && *end != '/' && !(braced && *end == '}')
        && !(ex->assignment && !braced && *end == ':')) {
        /* Quoting or expanding any of the name disables it. */
        if (strchr("\\'\"$`", *end))
            end = NULL;
        if (!end)
            break;
        end++;
    }
    if (!end || ex->skipping) {
        ex->input++;
        return append(ex, "~", 1, origin);
    }
    user = strndup(start, (size_t)(end - start));
    if (!user)
        return out_of_memory();
    home = home_directory(ex->state, user);
    if (home) {
        ok = append(ex, home, strlen(home), QUOTED);
        ex->input = end;
    } else {
        ok = append(ex, "~", 1, origin);
        ex->input++;
    }
    free(user);
    return ok;
}

/* Scanning */

static bool at_substitution(const char *text)
{
    /* Arithmetic expansion does not exist yet and stays as it is. */
    return *text == '`' || (text[0] == '$' && text[1] == '(' && text[2] != '(');
}

static bool skip_substitution(struct expansion *ex)
{
    const char *end = ex->input;

    if (*end == '$') {
        end = sh_substitution_end(end);
    } else {
        for (end++; *end && *end != '`'; end++)
            end += *end == '\\' && end[1];
        end = *end ? end + 1 : NULL;
    }
    if (!end)
        return fail("command substitution failed");
    ex->input = end;
    return true;
}

/* An arithmetic expansion is "$((" and not "$( (", which is a subshell. */
static bool at_arithmetic(const char *text)
{
    return text[0] == '$' && text[1] == '(' && text[2] == '(';
}

/*
 * The ')' that closes the parenthesis at text, which is the second '(' of
 * "$((". Quotes, backquotes and command substitutions hide their parentheses.
 */
static const char *closing_paren(const char *text)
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
            const char *end = sh_substitution_end(at);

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

/*
 * The parentheses do not pair up, so the text is a command substitution: the
 * command is the text between the outer parenthesis and the last one.
 */
static bool scan_command(struct expansion *ex, const char *end,
    enum quoting quoting)
{
    size_t length = (size_t)(end - ex->input) - 3;
    char *raw = malloc(length + 4);
    const char *pointer;
    char *output;
    bool ok;

    if (!raw)
        return out_of_memory();
    memcpy(raw, "$(", 2);
    memcpy(raw + 2, ex->input + 2, length);
    memcpy(raw + 2 + length, ")", 2);
    pointer = raw;
    output = sh_capture_expansion(ex->state, &pointer, ex->status);
    free(raw);
    if (!output)
        return fail("command substitution failed");
    ok = append_value(ex, output, quoting);
    free(output);
    ex->input = end;
    return ok;
}

/*
 * The text inside "$((" and the closing "))" is expanded as if it were in
 * double quotes, and then evaluated. The result is a decimal number.
 */
static bool scan_arithmetic(struct expansion *ex, enum quoting quoting)
{
    const char *end = sh_substitution_end(ex->input);
    const char *close;
    char *raw = NULL;
    char *expression = NULL;
    char text[32];
    intmax_t value = 0;
    const char *error = NULL;
    bool ok;

    if (!end)
        return fail("unterminated arithmetic expansion");
    if (end - ex->input < 5)
        return fail("unterminated arithmetic expansion");
    if (ex->depth >= MAX_ARITHMETIC_DEPTH)
        return fail("expansion nested too deeply");
    if (ex->skipping) {
        ex->input = end;
        return true;
    }
    /* The second parenthesis must be closed just before the last one, or
       this is a command substitution. */
    close = closing_paren(ex->input + 2);
    if (!close || close != end - 2)
        return scan_command(ex, end, quoting);
    /* The text between "$((" and "))". */
    raw = strndup(ex->input + 3, (size_t)(end - ex->input) - 5);
    if (!raw)
        return out_of_memory();
    expression = expand_to_string(ex->state, ex->assignable, raw, ARITHMETIC,
        false, ex->status, ex->depth);
    free(raw);
    if (!expression)
        return false;
    ok = sh_arithmetic(ex->state, ex->assignable, expression, &value, &error);
    free(expression);
    if (!ok)
        return fail("arithmetic: %s", error ? error : "syntax error");
    snprintf(text, sizeof text, "%" PRIdMAX, value);
    ex->input = end;
    return append(ex, text, strlen(text),
        quoting == UNQUOTED ? RESULT : QUOTED);
}

static bool scan_substitution(struct expansion *ex, enum quoting quoting)
{
    char *output;
    bool ok;

    if (ex->skipping)
        return skip_substitution(ex);
    output = sh_capture_expansion(ex->state, &ex->input, ex->status);
    if (!output)
        return fail("command substitution failed");
    ok = append_value(ex, output, quoting);
    free(output);
    return ok;
}

/*
 * A process substitution in an unquoted word: <(list) or >(list). The list
 * runs in a child, and the word becomes the path of a descriptor that the
 * command reads from or writes to.
 */
static bool scan_procsub(struct expansion *ex, bool output)
{
    const char *end = sh_procsub_end(ex->input);
    char *list;
    char *path;
    bool ok;

    if (!end)
        return fail("unterminated process substitution");
    if (ex->skipping) {
        ex->input = end;
        return true;
    }
    list = strndup(ex->input + 2, (size_t)(end - ex->input) - 3);
    if (!list)
        return out_of_memory();
    path = sh_procsub_create(ex->state, list, output);
    free(list);
    if (!path)
        return fail("process substitution failed");
    ok = append(ex, path, strlen(path), QUOTED);
    free(path);
    ex->input = end;
    return ok;
}

static bool scan_dollar(struct expansion *ex, enum quoting quoting,
    enum origin origin)
{
    struct parameter parameter;
    size_t length;
    bool ok;

    ex->input++;
    if (*ex->input == '{') {
        ex->input++;
        return expand_braced(ex, quoting);
    }
    length = parameter_length(ex->input);
    if (length == 0)
        return append(ex, "$", 1, origin);
    /* Without braces, only one digit belongs to it. */
    if (*ex->input >= '0' && *ex->input <= '9')
        length = 1;
    if (!read_parameter(ex, &parameter, length))
        return false;
    ok = append_parameter(ex, &parameter, quoting);
    free_parameter(&parameter);
    return ok;
}

static bool scan_backslash(struct expansion *ex, enum quoting quoting,
    bool braced, enum origin origin)
{
    char next = ex->input[1];
    bool escapes = next != '\0';

    if (quoting == DOUBLE_QUOTED)
        escapes = next && (strchr("$`\"\\\n", next) || (braced && next == '}'));
    else if (quoting == HEREDOC_BODY)
        escapes = next && strchr("$`\\\n", next);
    if (!escapes) {
        ex->input++;
        return append(ex, "\\", 1, origin);
    }
    ex->input += 2;
    return next == '\n' || append(ex, &next, 1, QUOTED);
}

static bool scan_single_quotes(struct expansion *ex)
{
    const char *start = ex->input + 1;
    const char *end = strchr(start, '\'');

    if (!end)
        return fail("unterminated quote");
    ex->input = end + 1;
    return append_empty(ex) && append(ex, start, (size_t)(end - start), QUOTED);
}

static bool scan_double_quotes(struct expansion *ex)
{
    ex->input++;
    if (!append_empty(ex) || !scan_text(ex, DOUBLE_QUOTED, false))
        return false;
    if (*ex->input != '"')
        return fail("unterminated quote");
    ex->input++;
    return true;
}

/*
 * Expand up to the end of the input, or to the unquoted } if braced, or to the
 * closing " if double-quoted and not braced. Leaves the input at that byte.
 */
static bool scan_text(struct expansion *ex, enum quoting quoting, bool braced)
{
    enum origin origin = QUOTED;
    bool tilde = quoting == UNQUOTED;
    bool ok = true;

    if (quoting == UNQUOTED)
        origin = braced ? RESULT : LITERAL;
    if (ex->depth == MAX_DEPTH)
        return fail("expansion nested too deeply");
    ex->depth++;
    while (ok && *ex->input) {
        char c = *ex->input;
        bool tilde_here = tilde;

        tilde = false;
        if (braced && c == '}')
            break;
        if (c == '"' && quoting == DOUBLE_QUOTED && !braced)
            break;
        if (c == '\\') {
            ok = scan_backslash(ex, quoting, braced, origin);
        } else if (at_arithmetic(ex->input)) {
            ok = scan_arithmetic(ex, quoting);
        } else if (at_substitution(ex->input)) {
            ok = scan_substitution(ex, quoting);
        } else if (c == '$') {
            ok = scan_dollar(ex, quoting, origin);
        } else if (c == '\'' && quoting == UNQUOTED) {
            ok = scan_single_quotes(ex);
        } else if (c == '"' && quoting != HEREDOC_BODY) {
            ok = scan_double_quotes(ex);
        } else if (quoting == UNQUOTED && (c == '<' || c == '>')
            && ex->input[1] == '(') {
            ok = scan_procsub(ex, c == '>');
        } else if (c == '~' && tilde_here) {
            ok = expand_tilde(ex, braced, origin);
        } else {
            ok = append(ex, ex->input++, 1, origin);
            tilde = c == ':' && ex->assignment && !braced
                && quoting == UNQUOTED;
        }
    }
    ex->depth--;
    return ok;
}

static char *expand_to_string(const struct sh_state *state,
    struct sh_state *assignable, const char *raw, enum quoting quoting,
    bool assignment, int *status, unsigned depth)
{
    struct expansion ex = {.state = state, .assignable = assignable,
        .input = raw, .assignment = assignment, .status = status,
        .depth = depth};
    char *text = NULL;

    if (scan_text(&ex, quoting, false))
        text = cells_to_string(ex.cells.items, ex.cells.count);
    free(ex.cells.items);
    return text;
}

char *sh_expand_word(const struct sh_state *state, const char *raw)
{
    return expand_to_string(state, NULL, raw, UNQUOTED, false, NULL, 0);
}

char *sh_expand_pattern(struct sh_state *state, const char *raw)
{
    struct expansion ex = {.state = state, .assignable = state, .input = raw};
    char *pattern = NULL;

    if (scan_text(&ex, UNQUOTED, false))
        pattern = make_pattern(ex.cells.items, ex.cells.count);
    free(ex.cells.items);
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

/* Fields */

/* Takes ownership of text. */
static bool add_field(struct sh_fields *fields, char *text)
{
    void *items = fields->items;

    if (!text)
        return false;
    /* One more for the terminating null. */
    if (!reserve(&items, &fields->capacity, fields->count, 2,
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

/* Is there an active pattern byte, not escaped by an active backslash? */
static bool has_pattern(const struct cell *cells, size_t count)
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

/*
 * Did a pattern, rather than literal text, match "." or ".."? glob may return
 * them for ".*", which is hardly ever wanted.
 */
static bool matches_dots(const char *pattern, const char *path)
{
    while (*path) {
        size_t length;
        size_t pattern_length;

        path += strspn(path, "/");
        pattern += strspn(pattern, "/");
        length = strcspn(path, "/");
        pattern_length = strcspn(pattern, "/");
        if (length && length <= 2 && strspn(path, ".") >= length
            && strcspn(pattern, "*?[") < pattern_length)
            return true;
        path += length;
        pattern += pattern_length;
    }
    return false;
}

/* Append matching pathnames. *matched stays false if there are none. */
static bool expand_pathnames(struct sh_fields *fields, const char *pattern,
    bool *matched)
{
    glob_t found = {0};
    int result;
    bool ok = true;

    *matched = false;
    /* Some implementations silently cut longer patterns short. */
    if (strlen(pattern) >= PATH_MAX)
        return true;
    result = glob(pattern, 0, NULL, &found);
    if (result == GLOB_NOSPACE)
        ok = out_of_memory();
    for (size_t i = 0; ok && result == 0 && i < found.gl_pathc; i++) {
        char *path;

        if (matches_dots(pattern, found.gl_pathv[i]))
            continue;
        *matched = true;
        path = strdup(found.gl_pathv[i]);
        ok = path ? add_field(fields, path) : out_of_memory();
    }
    globfree(&found);
    return ok;
}

/* Is there nothing but quotes around a "$@" without parameters? */
static bool vanishes(const struct cell *cells, size_t count)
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
    if (vanishes(cells, count))
        return true;
    if (pathnames && has_pattern(cells, count)) {
        char *pattern = make_pattern(cells, count);
        bool matched = false;
        bool ok = pattern && expand_pathnames(fields, pattern, &matched);

        free(pattern);
        if (!ok || matched)
            return ok;
    }
    return add_field(fields, cells_to_string(cells, count));
}

static bool is_separator(const struct cell *cell, const char *separators)
{
    return cell->origin == RESULT && cell->byte
        && strchr(separators, cell->byte);
}

/*
 * A run of IFS white space ends a field, and so does any other IFS byte along
 * with the white space around it. Only the latter can make an empty field.
 */
static bool split_fields(struct sh_fields *fields, const struct cells *cells,
    const char *separators, bool pathnames)
{
    size_t start = 0;
    bool open = false;     /* cells from start on belong to a field. */
    bool absorbed = false; /* White space ended it; the next byte may join. */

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
            if (!finish_field(fields, cells->items + start, open ? i - start : 0, pathnames))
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
    struct expansion ex = {.state = state, .assignable = state, .input = raw,
        .status = status, .fields = true};
    const struct sh_var *ifs;
    bool ok = scan_text(&ex, UNQUOTED, false);

    if (ok) {
        ifs = sh_var_find(state, "IFS");
        ok = split_fields(fields, &ex.cells,
            ifs && ifs->has_value ? ifs->value : " \t\n",
            !sh_option_on(state, SH_NOGLOB));
    }
    free(ex.cells.items);
    return ok;
}

bool sh_expand_declaration(struct sh_state *state, const char *raw,
    struct sh_fields *fields)
{
    size_t prefix = (size_t)(strchr(raw, '=') - raw) + 1;
    char *value = sh_expand_assignment(state, raw + prefix, NULL);
    size_t size;
    char *text;

    if (!value)
        return false;
    size = strlen(value) + 1;
    text = size <= SIZE_MAX - prefix ? malloc(prefix + size) : NULL;
    if (text) {
        memcpy(text, raw, prefix);
        memcpy(text + prefix, value, size);
    }
    free(value);
    return text ? add_field(fields, text) : out_of_memory();
}
