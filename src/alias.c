#include "alias.h"
#include "shell.h"

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* What aliases may add to a source, and how often one may lead to another. */
#define MAX_GROWTH ((size_t)1 << 20)
#define MAX_NESTED 10000

struct alias {
    char *name;
    char *value;
    struct alias *next;
};

/* Sorted by name. */
static struct alias *aliases;

static struct alias **find_link(const char *name)
{
    struct alias **link = &aliases;

    while (*link && strcmp((*link)->name, name) < 0)
        link = &(*link)->next;
    return link;
}

static struct alias *find(const char *name)
{
    struct alias *alias = *find_link(name);

    return alias && strcmp(alias->name, name) == 0 ? alias : NULL;
}

const char *sh_alias_find(const char *name)
{
    struct alias *alias = find(name);

    return alias ? alias->value : NULL;
}

const char *sh_alias_name(size_t index)
{
    const struct alias *alias = aliases;

    while (alias && index-- > 0)
        alias = alias->next;
    return alias ? alias->name : NULL;
}

static void remove_at(struct alias **link)
{
    struct alias *alias = *link;

    *link = alias->next;
    free(alias->name);
    free(alias->value);
    free(alias);
}

void sh_alias_destroy(void)
{
    while (aliases)
        remove_at(&aliases);
}

static bool set(const char *name, size_t length, const char *value)
{
    struct alias *added = calloc(1, sizeof *added);
    struct alias **link;

    if (added) {
        added->name = strndup(name, length);
        added->value = strdup(value);
    }
    if (!added || !added->name || !added->value) {
        if (added) {
            free(added->name);
            free(added->value);
        }
        free(added);
        return false;
    }
    link = find_link(added->name);
    if (*link && strcmp((*link)->name, added->name) == 0)
        remove_at(link);
    added->next = *link;
    *link = added;
    return true;
}

/* Expansion */

/* A value put into the text. It reaches up to where the rest begins. */
struct region {
    const char *name; /* Borrowed: the table does not change meanwhile. */
    size_t rest;      /* The length of the text behind the value. */
    bool blank_end;
};

struct expansion {
    char *text;
    size_t length;
    size_t position;
    size_t limit;
    struct region *regions;
    size_t region_count;
    size_t region_capacity;
    size_t nested;
    bool first;   /* The next word begins a command, so a brace is no name. */
    bool leading; /* The next word can be the name of a command. */
    bool forced;  /* It is looked up wherever it stands. */
    bool operand; /* It belongs to a redirection. */
    bool changed;
};

static bool is_blank(char c)
{
    return c == ' ' || c == '\t';
}

static bool is_active(const struct expansion *ex, const char *name)
{
    for (size_t i = 0; i < ex->region_count; i++) {
        if (strcmp(ex->regions[i].name, name) == 0)
            return true;
    }
    return false;
}

/* Leave the values that end before the token. */
static void leave_regions(struct expansion *ex, size_t begin)
{
    while (ex->region_count > 0
        && ex->length - begin <= ex->regions[ex->region_count - 1].rest) {
        /* After a value that ends with a blank the next word counts, too. */
        ex->forced |= ex->regions[--ex->region_count].blank_end;
    }
}

static bool replace(struct expansion *ex, const struct alias *alias,
    size_t begin, size_t end)
{
    size_t value = strlen(alias->value);
    size_t rest = ex->length - end;
    /* An operator behind the name must not become one with the end of the value. */
    bool space = value > 0 && ex->text[end] && strchr("<>&|", ex->text[end]);
    size_t length;
    char *text;

    if (ex->region_count > 0 && ++ex->nested > MAX_NESTED) {
        errno = E2BIG;
        return false;
    }
    if (value >= ex->limit || begin + rest > ex->limit - value - space) {
        errno = E2BIG;
        return false;
    }
    if (ex->region_count == ex->region_capacity) {
        size_t capacity = ex->region_capacity ? ex->region_capacity * 2 : 8;
        struct region *regions = realloc(ex->regions, capacity * sizeof *regions);

        if (!regions)
            return false;
        ex->regions = regions;
        ex->region_capacity = capacity;
    }
    length = begin + value + space + rest;
    if (length > ex->length) {
        text = realloc(ex->text, length + 1);
        if (!text)
            return false;
        ex->text = text;
    }
    memmove(ex->text + begin + value + space, ex->text + end, rest + 1);
    memcpy(ex->text + begin, alias->value, value);
    if (space)
        ex->text[begin + value] = ' ';
    ex->length = length;
    ex->position = begin;
    ex->regions[ex->region_count++] = (struct region){
        .name = alias->name,
        .rest = rest,
        .blank_end = value > 0 && is_blank(alias->value[value - 1]),
    };
    /* The value starts where the name stood. */
    ex->forced = true;
    ex->changed = true;
    return true;
}

static bool is_assignment(const char *text)
{
    const char *equals = strchr(text, '=');
    char *name;
    bool valid;

    if (!equals)
        return false;
    name = strndup(text, (size_t)(equals - text));
    valid = name && sh_name_valid(name);
    free(name);
    return valid;
}

/* Go past a word or replace it. The token has absolute offsets. */
static bool take_word(struct expansion *ex, const struct sh_token *token)
{
    const char *text = token->text;
    char next = ex->text[token->end];
    bool brace = ex->first && (strcmp(text, "{") == 0 || strcmp(text, "}") == 0);
    bool number = (next == '<' || next == '>')
        && text[strspn(text, "0123456789")] == '\0';

    if ((ex->forced || (ex->leading && !ex->operand)) && !brace && !number) {
        const struct alias *alias = find(text);

        /* A quoted word keeps its quotes, so it is never a name. */
        if (alias && !is_active(ex, text))
            return replace(ex, alias, token->begin, token->end);
    }
    ex->forced = false;
    ex->first = brace;
    if (ex->operand)
        ex->operand = false;
    else if (!number && !brace && !is_assignment(text))
        ex->leading = false;
    ex->position = token->end;
    return true;
}

static bool is_redirection(enum sh_token_kind kind)
{
    return kind == SH_IN || kind == SH_OUT || kind == SH_APPEND
        || kind == SH_HEREDOC || kind == SH_HEREDOC_STRIP
        || kind == SH_DUP_IN || kind == SH_DUP_OUT;
}

static bool expand(struct expansion *ex)
{
    for (;;) {
        struct sh_token token;
        size_t start = ex->position;
        enum sh_parse_result result = sh_lex_token(ex->text + start, &token);
        bool ok = true;

        if (result != SH_PARSE_OK) {
            errno = ENOMEM;
            /* The lexer will meet the same error and report it. */
            return result != SH_PARSE_NOMEM;
        }
        token.begin += start;
        token.end += start;
        if (token.kind == SH_END)
            return true;
        leave_regions(ex, token.begin);
        if (token.kind == SH_WORD) {
            ok = take_word(ex, &token);
        } else {
            ex->forced = false;
            ex->operand = is_redirection(token.kind);
            ex->first = !ex->operand;
            if (!ex->operand)
                ex->leading = token.kind != SH_CLOSE;
            ex->position = token.end;
        }
        free(token.text);
        if (!ok)
            return false;
    }
}

bool sh_alias_expand(const char *source, char **expanded)
{
    struct expansion ex = {.length = strlen(source), .first = true, .leading = true};
    int error = ENOMEM;
    bool ok;

    *expanded = NULL;
    if (!aliases)
        return true;
    ex.text = strdup(source);
    ex.limit = ex.length < SIZE_MAX - MAX_GROWTH ? ex.length + MAX_GROWTH : SIZE_MAX;
    ok = ex.text && expand(&ex);
    if (!ok && ex.text)
        error = errno;
    free(ex.regions);
    if (ok && ex.changed) {
        *expanded = ex.text;
        return true;
    }
    free(ex.text);
    errno = error;
    return ok;
}

/* The builtins */

static int diagnostic(const char *command, const char *subject, const char *message)
{
    fprintf(stderr, "42sh: %s: %s: %s\n", command, subject, message);
    return 1;
}

/* In a form that the shell can read again. */
static int print(const struct alias *alias)
{
    const char *options = *alias->name == '-' ? "-- " : "";
    const char *value = alias->value;
    bool ok = dprintf(STDOUT_FILENO, "alias %s%s='", options, alias->name) >= 0;

    while (ok && *value) {
        int length = (int)strcspn(value, "'");

        ok = dprintf(STDOUT_FILENO, "%.*s", length, value) >= 0;
        value += length;
        for (; ok && *value == '\''; value++)
            ok = dprintf(STDOUT_FILENO, "'\\''") >= 0;
    }
    if (!ok || dprintf(STDOUT_FILENO, "'\n") < 0)
        return diagnostic("alias", "write error", strerror(errno));
    return 0;
}

/* Also the characters that would never let the name be a whole word. */
static bool valid_name(const char *name, size_t length)
{
    return length > 0 && strcspn(name, " \t\n;&|()<>'\"\\$`/") >= length;
}

static int alias_operand(const char *operand)
{
    const char *equals = strchr(operand, '=');
    const struct alias *alias;

    if (!equals || equals == operand) {
        alias = find(operand);
        return alias ? print(alias) : diagnostic("alias", operand, "not found");
    }
    if (!valid_name(operand, (size_t)(equals - operand)))
        return diagnostic("alias", operand, "invalid alias name");
    if (!set(operand, (size_t)(equals - operand), equals + 1))
        return diagnostic("alias", operand, "out of memory");
    return 0;
}

int sh_alias_builtin(char *const argv[])
{
    bool all = !argv[1];
    int status = 0;

    argv++;
    if (*argv && strcmp(*argv, "-p") == 0) {
        all = true;
        argv++;
    }
    if (*argv && strcmp(*argv, "--") == 0) {
        argv++;
        all |= !*argv;
    } else if (*argv && **argv == '-' && (*argv)[1]) {
        fputs("usage: alias [-p] [name[=value] ...]\n", stderr);
        return 2;
    }
    for (struct alias *alias = aliases; all && alias && !status; alias = alias->next)
        status = print(alias);
    for (; *argv; argv++)
        status |= alias_operand(*argv);
    return status;
}

int sh_unalias_builtin(char *const argv[])
{
    bool invalid = false;
    int status = 0;

    argv++;
    if (*argv && strcmp(*argv, "-a") == 0) {
        sh_alias_destroy();
        return 0;
    }
    if (*argv && strcmp(*argv, "--") == 0)
        argv++;
    else
        invalid = *argv && **argv == '-' && (*argv)[1];
    if (invalid || !*argv) {
        fputs("usage: unalias -a | name ...\n", stderr);
        return 2;
    }
    for (; *argv; argv++) {
        if (find(*argv))
            remove_at(find_link(*argv));
        else
            status = diagnostic("unalias", *argv, "not found");
    }
    return status;
}
