#include "manual.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define MAX_PAGE ((size_t)8 * 1024 * 1024)

static bool is_option_character(char c)
{
    return isalnum((unsigned char)c) || (c && strchr("-_+?@#.:%!", c));
}

static void add_option(struct sh_candidates *list, const char *text, size_t length,
    const char *end, const char *prefix)
{
    char *option;

    while (length > 2 && strchr(".:", text[length - 1]))
        length--;
    if (length < 2 || (length == 2 && text[1] == '-')
        || (length > 2 && 1 + strspn(text + 1, "0123456789") >= length))
        return;
    option = strndup(text, length);
    if (option && sh_starts_with(option, prefix))
        sh_candidates_add(list, option, end);
    free(option);
}

static void add_negatable_option(struct sh_candidates *list, const char *name, size_t length,
    const char *end, const char *prefix)
{
    struct sh_text option = {0};

    sh_text_append(&option, "--", 2);
    sh_text_append(&option, name, length);
    if (!option.failed)
        add_option(list, option.data, option.length, end, prefix);
    option.length = 2;
    sh_text_append(&option, "no-", 3);
    sh_text_append(&option, name, length);
    if (!option.failed)
        add_option(list, option.data, option.length, "", prefix);
    free(option.data);
}

static void add_options_from_heading(struct sh_candidates *list, const char *text,
    const char *prefix)
{
    static const char negatable[] = "--[no-]";

    text += strspn(text, " \t");
    if (*text != '-')
        return;
    while (*text) {
        bool either = sh_starts_with(text, negatable);
        const char *name = text;
        const char *end = "";
        size_t length = 0;

        if (either)
            name += sizeof negatable - 1;
        while (is_option_character(name[length]))
            length++;
        if (name[length] == '=')
            end = "=";
        if (either)
            add_negatable_option(list, name, length, end, prefix);
        else if (*text == '-')
            add_option(list, text, length, end, prefix);
        text = name + length;
        text += strcspn(text, " \t,|/");
        text += strspn(text, " \t,|/");
    }
}

static const char *skip_escape_name(const char *text)
{
    size_t length = 1;

    if (*text == '[')
        length = strcspn(text, "]") + 1;
    else if (*text == '(')
        length = 3;
    return text + strnlen(text, length);
}

static void remove_escapes(char *line)
{
    const char *in = line;
    char *out = line;

    while (*in) {
        char c = *in++;

        if (c != '\\') {
            *out++ = c;
            continue;
        }
        c = *in;
        if (!c)
            break;
        in++;
        if (c == '"') {
            break;
        } else if (c == '-') {
            *out++ = '-';
        } else if (c == ' ' || c == '~' || c == '0') {
            *out++ = ' ';
        } else if (c == 'e') {
            *out++ = '\\';
        } else if (strchr("f*FmMgkn", c)) {
            in = skip_escape_name(in);
        } else if (c == 's') {
            in += *in == '+' || *in == '-';
            in += strspn(in, "0123456789");
        } else if (c == '(' || c == '[') {
            if (sh_starts_with(in, "hy"))
                *out++ = '-';
            in = skip_escape_name(in - 1);
        } else if (strchr("hvwlLoDX", c) && *in == '\'') {
            in += 1 + strcspn(in + 1, "'");
            in += *in == '\'';
        }
    }
    *out = '\0';
}

static char *take_macro_argument(char **line)
{
    char *begin = *line + strspn(*line, " \t");
    char *in = begin;
    char *out = begin;
    bool quoted = *begin == '"';

    if (!*begin)
        return NULL;
    in += quoted;
    while (*in && (quoted || (*in != ' ' && *in != '\t'))) {
        if (quoted && *in == '"') {
            if (in[1] != '"')
                break;
            in++;
        }
        *out++ = *in++;
    }
    *line = *in ? in + 1 : in;
    *out = '\0';
    return begin;
}

static bool is_macro(const char *word)
{
    return isupper((unsigned char)word[0]) && islower((unsigned char)word[1])
        && (!word[2] || (islower((unsigned char)word[2]) && !word[3]));
}

struct mdoc_line {
    struct sh_candidates *list;
    const char *prefix;
    struct sh_text option;
    bool in_flag;
    bool in_name;
    bool optional;
};

static void finish_mdoc_option(struct mdoc_line *mdoc, const char *end)
{
    add_option(mdoc->list, mdoc->option.data, mdoc->option.length, end, mdoc->prefix);
    mdoc->option.length = 0;
}

static bool continues_mdoc_option(const char *word)
{
    return strcmp(word, "Ns") == 0 || strcmp(word, "Oo") == 0 || strcmp(word, "Op") == 0;
}

static void take_mdoc_macro(struct mdoc_line *mdoc, const char *macro)
{
    bool joins = strcmp(macro, "Ns") == 0;

    mdoc->optional = strcmp(macro, "Op") == 0 || strcmp(macro, "Oo") == 0
        || (mdoc->optional && joins);
    if (mdoc->optional && mdoc->option.length > 1)
        finish_mdoc_option(mdoc, "");
    mdoc->in_flag = strcmp(macro, "Fl") == 0;
    mdoc->in_name = strcmp(macro, "Ic") == 0 || strcmp(macro, "Cm") == 0
        || strcmp(macro, "Sy") == 0;
    if (mdoc->in_flag)
        sh_text_append(&mdoc->option, "-", 1);
    else if (!joins)
        mdoc->option.length = 0;
}

static void take_mdoc_text(struct mdoc_line *mdoc, const char *word)
{
    size_t length = 0;

    if (mdoc->in_flag && is_option_character(*word)) {
        while (is_option_character(word[length]))
            length++;
        if (mdoc->option.length == 0)
            sh_text_append(&mdoc->option, "-", 1);
        sh_text_append(&mdoc->option, word, length);
    } else if (mdoc->in_name && *word == '-') {
        add_options_from_heading(mdoc->list, word, mdoc->prefix);
    }
}

static void add_options_from_mdoc_line(struct sh_candidates *list, char *line, const char *prefix)
{
    struct mdoc_line mdoc = {.list = list, .prefix = prefix};

    while (!mdoc.option.failed) {
        const char *word = take_macro_argument(&line);
        bool macro = word && is_macro(word);

        if (word && *word == '=' && !macro) {
            if (mdoc.option.length > 0 && !mdoc.optional)
                finish_mdoc_option(&mdoc, "=");
            mdoc.option.length = 0;
        }
        if (mdoc.option.length > 0 && strspn(mdoc.option.data, "-") < mdoc.option.length
            && (!word || !continues_mdoc_option(word)))
            finish_mdoc_option(&mdoc, "");
        if (!word)
            break;
        if (macro)
            take_mdoc_macro(&mdoc, word);
        else
            take_mdoc_text(&mdoc, word);
    }
    free(mdoc.option.data);
}

static char *join_arguments(char *line, bool spaces)
{
    struct sh_text text = {0};
    char *word;

    sh_text_append(&text, "", 0);
    while ((word = take_macro_argument(&line)) != NULL) {
        if (spaces && text.length > 0)
            sh_text_append(&text, " ", 1);
        sh_text_append(&text, word, strlen(word));
    }
    if (text.failed) {
        free(text.data);
        return NULL;
    }
    return text.data;
}

static bool is_one_of(const char *word, const char *const *words)
{
    for (; *words; words++) {
        if (strcmp(word, *words) == 0)
            return true;
    }
    return false;
}

void sh_manual_parse(char *source, const char *prefix, struct sh_candidates *list)
{
    static const char *const heads[] = {
        "HP", "LP", "P", "PP", "SH", "SS", "TP", "TQ", NULL,
    };
    static const char *const fonts[] = {
        "B", "BI", "BR", "I", "IB", "IR", "R", "RB", "RI", "SB", "SM", NULL,
    };
    bool head = false;
    bool item = false;
    char *rest = NULL;

    for (char *line = strtok_r(source, "\n", &rest); line; line = strtok_r(NULL, "\n", &rest)) {
        char *macro;

        remove_escapes(line);
        if (*line != '.' && *line != '\'') {
            if (head)
                add_options_from_heading(list, line, prefix);
            head = false;
            continue;
        }
        line++;
        macro = take_macro_argument(&line);
        if (!macro)
            continue;
        if (strcmp(macro, "It") == 0) {
            item = strstr(line, "Xo") != NULL;
            add_options_from_mdoc_line(list, line, prefix);
        } else if (strcmp(macro, "Xc") == 0) {
            item = false;
        } else if (item && strcmp(macro, "Fl") == 0) {
            struct sh_text text = {0};

            sh_text_append(&text, "Fl ", 3);
            sh_text_append(&text, line, strlen(line));
            if (!text.failed)
                add_options_from_mdoc_line(list, text.data, prefix);
            free(text.data);
        } else if (strcmp(macro, "IP") == 0) {
            char *tag = take_macro_argument(&line);

            if (tag)
                add_options_from_heading(list, tag, prefix);
            head = !tag;
        } else if (is_one_of(macro, heads)) {
            head = true;
        } else if (is_one_of(macro, fonts) && head) {
            char *text = join_arguments(line, !macro[1] || macro[0] == 'S');

            if (text)
                add_options_from_heading(list, text, prefix);
            free(text);
            head = false;
        }
    }
}

static pid_t start_unpacking(const char *path, int *output)
{
    int ends[2];
    pid_t child;

    if (pipe(ends) != 0)
        return -1;
    child = fork();
    if (child == 0) {
        char *const argv[] = {"gzip", "-dc", "--", (char *)path, NULL};
        int null = open("/dev/null", O_RDWR);

        if (null < 0 || dup2(null, STDIN_FILENO) < 0 || dup2(null, STDERR_FILENO) < 0
            || dup2(ends[1], STDOUT_FILENO) < 0)
            _exit(1);
        if (null > STDERR_FILENO)
            close(null);
        if (ends[0] > STDERR_FILENO)
            close(ends[0]);
        if (ends[1] > STDERR_FILENO)
            close(ends[1]);
        execv("/usr/bin/gzip", argv);
        execv("/bin/gzip", argv);
        _exit(127);
    }
    close(ends[1]);
    if (child < 0)
        close(ends[0]);
    else
        *output = ends[0];
    return child;
}

static char *read_all(int input)
{
    struct sh_text text = {0};
    char buffer[16384];

    sh_text_append(&text, "", 0);
    while (!text.failed && text.length < MAX_PAGE) {
        ssize_t length = read(input, buffer, sizeof buffer);

        if (length < 0 && errno == EINTR)
            continue;
        if (length <= 0)
            break;
        sh_text_append(&text, buffer, (size_t)length);
    }
    if (text.failed) {
        free(text.data);
        return NULL;
    }
    return text.data;
}

static char *read_page_file(const char *path, bool packed)
{
    int input = -1;
    pid_t child = 0;
    char *text;

    if (packed) {
        if (access(path, R_OK) != 0)
            return NULL;
        child = start_unpacking(path, &input);
    } else {
        input = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    }
    if (input < 0)
        return NULL;
    text = read_all(input);
    close(input);
    while (child > 0 && waitpid(child, NULL, 0) < 0 && errno == EINTR)
        ;
    return text;
}

typedef bool (*visitor)(const char *directory, void *context);

static bool visit_child_directory(const char *parent, size_t length, const char *name,
    visitor visitor,
    void *context)
{
    struct sh_text path = {0};
    bool found;

    sh_text_append(&path, parent, length);
    sh_text_append(&path, name, strlen(name));
    found = !path.failed && visitor(path.data, context);
    free(path.data);
    return found;
}

static bool visit_directories(const struct sh_state *state, visitor visitor, void *context)
{
    static const char *const usual[] = {
        "/usr/local/share/man", "/usr/share/man",
        "/Library/Developer/CommandLineTools/usr/share/man", NULL,
    };
    const char *path = sh_var_value(state, "MANPATH", "");

    while (*path) {
        size_t length = strcspn(path, ":");

        if (length > 0 && visit_child_directory(path, length, "", visitor, context))
            return true;
        path += length + (path[length] == ':');
    }
    path = sh_var_value(state, "PATH", "");
    while (*path) {
        size_t length = strcspn(path, ":");
        size_t parent = length;

        while (parent > 0 && path[parent - 1] == '/')
            parent--;
        while (parent > 0 && path[parent - 1] != '/')
            parent--;
        if (parent > 0 && (visit_child_directory(path, parent, "share/man", visitor, context)
            || visit_child_directory(path, parent, "man", visitor, context)))
            return true;
        path += length + (path[length] == ':');
    }
    for (size_t i = 0; usual[i]; i++) {
        if (visitor(usual[i], context))
            return true;
    }
    return false;
}

struct page {
    const char *name;
    char *text;
};

static bool find_page(const char *directory, void *context)
{
    struct page *page = context;

    for (const char *section = "18"; *section && !page->text; section++) {
        struct sh_text path = {0};

        sh_text_append(&path, directory, strlen(directory));
        sh_text_append(&path, "/man", 4);
        sh_text_append(&path, section, 1);
        sh_text_append(&path, "/", 1);
        sh_text_append(&path, page->name, strlen(page->name));
        sh_text_append(&path, ".", 1);
        sh_text_append(&path, section, 1);
        if (!path.failed)
            page->text = read_page_file(path.data, false);
        sh_text_append(&path, ".gz", 3);
        if (!path.failed && !page->text)
            page->text = read_page_file(path.data, true);
        free(path.data);
    }
    return page->text != NULL;
}

static char *read_manual_page(const struct sh_state *state, const char *name)
{
    struct page page = {.name = name};
    char *target;
    size_t length;

    visit_directories(state, find_page, &page);
    if (!page.text || !sh_starts_with(page.text, ".so "))
        return page.text;
    target = page.text + 4;
    target[strcspn(target, " \t\n")] = '\0';
    if (strrchr(target, '/'))
        target = strrchr(target, '/') + 1;
    length = strlen(target);
    if (length > 3 && strcmp(target + length - 3, ".gz") == 0)
        target[length - 3] = '\0';
    if (strrchr(target, '.'))
        *strrchr(target, '.') = '\0';
    page.name = target;
    target = page.text;
    page.text = NULL;
    visit_directories(state, find_page, &page);
    free(target);
    return page.text;
}

static const char *file_name_of(const char *path)
{
    const char *slash = strrchr(path, '/');

    return slash ? slash + 1 : path;
}

void sh_manual_options(const struct sh_state *state, const char *command,
    const char *subcommand, const char *prefix, struct sh_candidates *list)
{
    char *source = NULL;

    command = file_name_of(command);
    if (!*command)
        return;
    if (subcommand && *subcommand && !strchr(subcommand, '/')) {
        struct sh_text name = {0};

        sh_text_append(&name, command, strlen(command));
        sh_text_append(&name, "-", 1);
        sh_text_append(&name, subcommand, strlen(subcommand));
        if (!name.failed)
            source = read_manual_page(state, name.data);
        free(name.data);
    }
    if (!source)
        source = read_manual_page(state, command);
    if (source)
        sh_manual_parse(source, prefix, list);
    free(source);
}

struct subcommands {
    const char *command;
    const char *prefix;
    struct sh_candidates *list;
};

static bool add_subcommands(const char *directory, void *context)
{
    const struct subcommands *wanted = context;
    size_t length = strlen(wanted->command);
    struct sh_text path = {0};
    struct dirent *entry;
    DIR *stream;

    sh_text_append(&path, directory, strlen(directory));
    sh_text_append(&path, "/man1", 5);
    stream = path.failed ? NULL : opendir(path.data);
    free(path.data);
    if (!stream)
        return false;
    while ((entry = readdir(stream)) != NULL) {
        char *name;
        char *end;

        if (!sh_starts_with(entry->d_name, wanted->command) || entry->d_name[length] != '-')
            continue;
        name = strdup(entry->d_name + length + 1);
        end = name ? strstr(name, ".1") : NULL;
        if (end)
            *end = '\0';
        if (end && *name && sh_starts_with(name, wanted->prefix))
            sh_candidates_add(wanted->list, name, "");
        free(name);
    }
    closedir(stream);
    return false;
}

void sh_manual_subcommands(const struct sh_state *state, const char *command,
    const char *prefix, struct sh_candidates *list)
{
    struct subcommands wanted = {file_name_of(command), prefix, list};

    if (*wanted.command)
        visit_directories(state, add_subcommands, &wanted);
}
