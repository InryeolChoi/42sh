#include "alias.h"
#include "position.h"
#include "shell.h"

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAX_GROWTH ((size_t)1 << 20)
#define MAX_NESTED 10000

struct alias {
    char *name;
    char *value;
    struct alias *next;
};

static struct alias *aliases;

static struct alias **find_alias_link(const char *name)
{
    struct alias **link = &aliases;

    while (*link && strcmp((*link)->name, name) < 0)
        link = &(*link)->next;
    return link;
}

static struct alias *find_alias(const char *name)
{
    struct alias *alias = *find_alias_link(name);

    return alias && strcmp(alias->name, name) == 0 ? alias : NULL;
}

const char *sh_alias_find(const char *name)
{
    struct alias *alias = find_alias(name);

    return alias ? alias->value : NULL;
}

const char *sh_alias_name(size_t index)
{
    const struct alias *alias = aliases;

    while (alias && index-- > 0)
        alias = alias->next;
    return alias ? alias->name : NULL;
}

static void remove_alias(struct alias **link)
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
        remove_alias(&aliases);
}

static bool set_alias(const char *name, size_t length, const char *value)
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
    link = find_alias_link(added->name);
    if (*link && strcmp((*link)->name, added->name) == 0)
        remove_alias(link);
    added->next = *link;
    *link = added;
    return true;
}

struct region {
    const char *name;
    size_t rest;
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
    struct sh_position place;
    bool forced;
    bool changed;
};

static bool is_blank(char c)
{
    return c == ' ' || c == '\t';
}

static bool is_alias_in_use(const struct expansion *expansion, const char *name)
{
    for (size_t i = 0; i < expansion->region_count; i++) {
        if (strcmp(expansion->regions[i].name, name) == 0)
            return true;
    }
    return false;
}

static void leave_finished_aliases(struct expansion *expansion, size_t begin)
{
    while (expansion->region_count > 0
        && expansion->length - begin <= expansion->regions[expansion->region_count - 1].rest) {
        expansion->forced |= expansion->regions[--expansion->region_count].blank_end;
    }
}

static bool replace_with_alias(struct expansion *expansion, const struct alias *alias,
    size_t begin, size_t end)
{
    size_t value = strlen(alias->value);
    size_t rest = expansion->length - end;
    bool space = value > 0 && expansion->text[end] && strchr("<>&|", expansion->text[end]);
    size_t length;
    char *text;

    if (expansion->region_count > 0 && ++expansion->nested > MAX_NESTED) {
        errno = E2BIG;
        return false;
    }
    if (value >= expansion->limit || begin + rest > expansion->limit - value - space) {
        errno = E2BIG;
        return false;
    }
    if (expansion->region_count == expansion->region_capacity) {
        size_t capacity = expansion->region_capacity ? expansion->region_capacity * 2 : 8;
        struct region *regions = realloc(expansion->regions, capacity * sizeof *regions);

        if (!regions)
            return false;
        expansion->regions = regions;
        expansion->region_capacity = capacity;
    }
    length = begin + value + space + rest;
    if (length > expansion->length) {
        text = realloc(expansion->text, length + 1);
        if (!text)
            return false;
        expansion->text = text;
    }
    memmove(expansion->text + begin + value + space, expansion->text + end, rest + 1);
    memcpy(expansion->text + begin, alias->value, value);
    if (space)
        expansion->text[begin + value] = ' ';
    expansion->length = length;
    expansion->position = begin;
    expansion->regions[expansion->region_count++] = (struct region){
        .name = alias->name,
        .rest = rest,
        .blank_end = value > 0 && is_blank(alias->value[value - 1]),
    };
    expansion->forced = true;
    expansion->changed = true;
    return true;
}

static bool pass_or_replace_word(struct expansion *expansion, const struct sh_token *token)
{
    const char *text = token->text;
    char next = expansion->text[token->end];
    bool number = (next == '<' || next == '>')
        && text[strspn(text, "0123456789")] == '\0';
    enum sh_role role = sh_position_word_role(&expansion->place, text, strlen(text));

    if (role != SH_ROLE_RESERVED && !number && (expansion->forced || role == SH_ROLE_NAME)) {
        const struct alias *alias = find_alias(text);

        if (alias && !is_alias_in_use(expansion, text))
            return replace_with_alias(expansion, alias, token->begin, token->end);
    }
    expansion->forced = false;
    sh_position_pass_word(&expansion->place, text, strlen(text), number);
    expansion->position = token->end;
    return true;
}

static bool expand_aliases(struct expansion *expansion)
{
    for (;;) {
        struct sh_token token;
        size_t start = expansion->position;
        enum sh_parse_result result = sh_lex_token(expansion->text + start, &token);
        bool ok = true;

        if (result != SH_PARSE_OK) {
            errno = ENOMEM;
            return result != SH_PARSE_NOMEM;
        }
        token.begin += start;
        token.end += start;
        if (token.kind == SH_END)
            return true;
        leave_finished_aliases(expansion, token.begin);
        if (token.kind == SH_WORD) {
            ok = pass_or_replace_word(expansion, &token);
        } else {
            expansion->forced = false;
            sh_position_pass_operator(&expansion->place, token.kind);
            expansion->position = token.end;
        }
        free(token.text);
        if (!ok)
            return false;
    }
}

bool sh_alias_expand(const char *source, char **expanded)
{
    struct expansion expansion = {.length = strlen(source), .place = SH_POSITION_START};
    int error = ENOMEM;
    bool ok;

    *expanded = NULL;
    if (!aliases)
        return true;
    expansion.text = strdup(source);
    expansion.limit = SIZE_MAX;
    if (expansion.length < SIZE_MAX - MAX_GROWTH)
        expansion.limit = expansion.length + MAX_GROWTH;
    ok = expansion.text && expand_aliases(&expansion);
    if (!ok && expansion.text)
        error = errno;
    free(expansion.regions);
    if (ok && expansion.changed) {
        *expanded = expansion.text;
        return true;
    }
    free(expansion.text);
    errno = error;
    return ok;
}

static int print_error(const char *command, const char *subject, const char *message)
{
    fprintf(stderr, "42sh: %s: %s: %s\n", command, subject, message);
    return 1;
}

static int print_alias(const struct alias *alias)
{
    const char *value = alias->value;
    bool ok = dprintf(STDOUT_FILENO, "%s='", alias->name) >= 0;

    while (ok && *value) {
        int length = (int)strcspn(value, "'");

        ok = dprintf(STDOUT_FILENO, "%.*s", length, value) >= 0;
        value += length;
        for (; ok && *value == '\''; value++)
            ok = dprintf(STDOUT_FILENO, "'\\''") >= 0;
    }
    if (!ok || dprintf(STDOUT_FILENO, "'\n") < 0)
        return print_error("alias", "write error", strerror(errno));
    return 0;
}

static bool is_valid_alias_name(const char *name, size_t length)
{
    return length > 0 && strcspn(name, " \t\n;&|()<>'\"\\$`/") >= length;
}

static int define_or_print_alias(const char *operand)
{
    const char *equals = strchr(operand, '=');
    const struct alias *alias;

    if (!equals || equals == operand) {
        alias = find_alias(operand);
        if (!alias)
            return print_error("alias", operand, "not found");
        return print_alias(alias);
    }
    if (!is_valid_alias_name(operand, (size_t)(equals - operand)))
        return print_error("alias", operand, "invalid alias name");
    if (!set_alias(operand, (size_t)(equals - operand), equals + 1))
        return print_error("alias", operand, "out of memory");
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
        status = print_alias(alias);
    for (; *argv; argv++)
        status |= define_or_print_alias(*argv);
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
        if (find_alias(*argv))
            remove_alias(find_alias_link(*argv));
        else
            status = print_error("unalias", *argv, "not found");
    }
    return status;
}
