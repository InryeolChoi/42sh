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

/* A page with more than this is cut off. */
#define MAX_PAGE ((size_t)8 * 1024 * 1024)

/* Options in text */

static bool option_byte(char c)
{
    return isalnum((unsigned char)c) || (c && strchr("-_+?@#.:%!", c));
}

/* Add an option. end is "=" if its argument has to follow that. */
static void add_option(struct sh_candidates *list, const char *text, size_t length,
    const char *end, const char *prefix)
{
    char *option;

    /* A sentence can end here. */
    while (length > 2 && strchr(".:", text[length - 1]))
        length--;
    /* Nor is a number of several digits an option. */
    if (length < 2 || (length == 2 && text[1] == '-')
        || (length > 2 && 1 + strspn(text + 1, "0123456789") >= length))
        return;
    option = strndup(text, length);
    if (option && sh_starts_with(option, prefix))
        sh_candidates_add(list, option, end);
    free(option);
}

/* Add --name and --no-name for "--[no-]name". */
static void add_negatable(struct sh_candidates *list, const char *name, size_t length,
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

/* Take the options from the head of a paragraph, like "-f FILE, --file=FILE". */
static void take_head(struct sh_candidates *list, const char *text, const char *prefix)
{
    static const char negatable[] = "--[no-]";

    text += strspn(text, " \t");
    if (*text != '-')
        return;
    while (*text) {
        bool either = sh_starts_with(text, negatable);
        const char *name = text + (either ? sizeof negatable - 1 : 0);
        size_t length = 0;

        while (option_byte(name[length]))
            length++;
        if (either)
            add_negatable(list, name, length, name[length] == '=' ? "=" : "", prefix);
        else if (*text == '-')
            add_option(list, text, length, name[length] == '=' ? "=" : "", prefix);
        text = name + length;
        /* Only what stands behind a separator is another option. */
        text += strcspn(text, " \t,|/");
        text += strspn(text, " \t,|/");
    }
}

/* The source of a page */

/* Go past the name behind a "\f", "\*" or the like: x, (xx or [xxx]. */
static const char *skip_name(const char *text)
{
    if (*text == '[') {
        text += strcspn(text, "]");
        return *text ? text + 1 : text;
    }
    for (int left = *text == '(' ? 3 : 1; left > 0 && *text; left--)
        text++;
    return text;
}

/* Replace the escape sequences in a line by what they print, as far as it matters. */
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
            in = skip_name(in);
        } else if (c == 's') {
            in += *in == '+' || *in == '-';
            in += strspn(in, "0123456789");
        } else if (c == '(' || c == '[') {
            if (sh_starts_with(in, "hy"))
                *out++ = '-';
            in = skip_name(in - 1);
        } else if (strchr("hvwlLoDX", c) && *in == '\'') {
            in += 1 + strcspn(in + 1, "'");
            in += *in == '\'';
        }
        /* The others print nothing, or a space too thin to count. */
    }
    *out = '\0';
}

/* Take the next argument of a macro, with its quotes removed. Null at the end. */
static char *next_argument(char **line)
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

/* A macro of mdoc within a line, such as Fl or Ns. */
static bool is_macro(const char *word)
{
    return isupper((unsigned char)word[0]) && islower((unsigned char)word[1])
        && (!word[2] || (islower((unsigned char)word[2]) && !word[3]));
}

/* Take the options from a line of mdoc, like "Fl f Ar file , Fl Fl file Ns = Ns Ar file". */
static void take_mdoc(struct sh_candidates *list, char *line, const char *prefix)
{
    struct sh_text option = {0};
    bool flag = false;     /* The words are options without their hyphen. */
    bool name = false;     /* They are options with it, if any. */
    bool optional = false; /* The argument of the option can be left out. */
    char *word;

    while (!option.failed) {
        bool macro;
        bool flag_macro;

        word = next_argument(&line);
        macro = word && is_macro(word);
        flag_macro = macro && strcmp(word, "Fl") == 0;
        if (word && *word == '=' && !macro) {
            if (option.length > 0 && !optional)
                add_option(list, option.data, option.length, "=", prefix);
            option.length = 0;
        }
        /* "Fl Fl" makes two hyphens. Only Ns and brackets can come before a "=". */
        if (option.length > 0 && strspn(option.data, "-") < option.length
            && (!word || (strcmp(word, "Ns") != 0 && strcmp(word, "Oo") != 0
                && strcmp(word, "Op") != 0))) {
            add_option(list, option.data, option.length, "", prefix);
            option.length = 0;
        }
        if (!word)
            break;
        if (macro) {
            optional = strcmp(word, "Op") == 0 || strcmp(word, "Oo") == 0
                || (optional && strcmp(word, "Ns") == 0);
            if (optional && option.length > 1) {
                add_option(list, option.data, option.length, "", prefix);
                option.length = 0;
            }
            if (flag_macro) {
                sh_text_append(&option, "-", 1);
            } else if (strcmp(word, "Ns") != 0) {
                option.length = 0;
            }
            if (strcmp(word, "Ns") != 0) {
                flag = flag_macro;
                name = strcmp(word, "Ic") == 0 || strcmp(word, "Cm") == 0
                    || strcmp(word, "Sy") == 0;
            } else {
                flag = false;
                name = false;
            }
        } else if (flag && option_byte(*word)) {
            size_t length = 0;

            while (option_byte(word[length]))
                length++;
            if (option.length == 0)
                sh_text_append(&option, "-", 1);
            sh_text_append(&option, word, length);
        } else if (name && *word == '-') {
            take_head(list, word, prefix);
        }
    }
    free(option.data);
}

/* The words of a macro that sets a font, as one line. */
static char *join_arguments(char *line, bool spaces)
{
    struct sh_text text = {0};
    char *word;

    sh_text_append(&text, "", 0);
    while ((word = next_argument(&line)) != NULL) {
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

static bool one_of(const char *word, const char *const *words)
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
    bool head = false;  /* The next text begins a paragraph. */
    bool item = false;  /* Within the head of an item that has several lines. */
    char *rest = NULL;

    for (char *line = strtok_r(source, "\n", &rest); line; line = strtok_r(NULL, "\n", &rest)) {
        char *macro;

        remove_escapes(line);
        if (*line != '.' && *line != '\'') {
            if (head)
                take_head(list, line, prefix);
            head = false;
            continue;
        }
        line++;
        macro = next_argument(&line);
        if (!macro)
            continue;
        if (strcmp(macro, "It") == 0) {
            item = strstr(line, "Xo") != NULL;
            take_mdoc(list, line, prefix);
        } else if (strcmp(macro, "Xc") == 0) {
            item = false;
        } else if (item && strcmp(macro, "Fl") == 0) {
            /* next_argument has ended the name with a null byte. */
            struct sh_text text = {0};

            sh_text_append(&text, "Fl ", 3);
            sh_text_append(&text, line, strlen(line));
            if (!text.failed)
                take_mdoc(list, text.data, prefix);
            free(text.data);
        } else if (strcmp(macro, "IP") == 0) {
            char *tag = next_argument(&line);

            if (tag)
                take_head(list, tag, prefix);
            head = !tag;
        } else if (one_of(macro, heads)) {
            head = true;
        } else if (one_of(macro, fonts) && head) {
            /* Those with two fonts put nothing between their arguments. */
            char *text = join_arguments(line, !macro[1] || macro[0] == 'S');

            if (text)
                take_head(list, text, prefix);
            free(text);
            head = false;
        }
    }
}

/* Finding pages */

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

/* Everything up to the end, as text. Null if that fails. */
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

static char *read_page(const char *path, bool packed)
{
    int input = -1;
    pid_t child = 0;
    char *text;

    if (packed) {
        if (access(path, R_OK) != 0)
            return NULL;
        child = start_unpacking(path, &input);
    } else {
        /* Not a pipe that nobody writes to. */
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

/* Visit parent/name. */
static bool visit(const char *parent, size_t length, const char *name, visitor visitor,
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

static const char *variable(const struct sh_state *state, const char *name)
{
    const struct sh_var *var = sh_var_find(state, name);

    return var && var->has_value ? var->value : "";
}

/* Visit the directories with pages until the visitor returns true. */
static bool visit_directories(const struct sh_state *state, visitor visitor, void *context)
{
    static const char *const usual[] = {
        "/usr/local/share/man", "/usr/share/man",
        "/Library/Developer/CommandLineTools/usr/share/man", NULL,
    };
    const char *path = variable(state, "MANPATH");

    while (*path) {
        size_t length = strcspn(path, ":");

        if (length > 0 && visit(path, length, "", visitor, context))
            return true;
        path += length + (path[length] == ':');
    }
    path = variable(state, "PATH");
    while (*path) {
        size_t length = strcspn(path, ":");
        size_t parent = length;

        while (parent > 0 && path[parent - 1] == '/')
            parent--;
        while (parent > 0 && path[parent - 1] != '/')
            parent--;
        if (parent > 0 && (visit(path, parent, "share/man", visitor, context)
            || visit(path, parent, "man", visitor, context)))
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
            page->text = read_page(path.data, false);
        sh_text_append(&path, ".gz", 3);
        if (!path.failed && !page->text)
            page->text = read_page(path.data, true);
        free(path.data);
    }
    return page->text != NULL;
}

/* The source of the page of a command, or null. */
static char *page_of(const struct sh_state *state, const char *name)
{
    struct page page = {.name = name};
    char *target;
    size_t length;

    visit_directories(state, find_page, &page);
    /* A page can consist of the path of another one. */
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

static const char *last_part(const char *path)
{
    const char *slash = strrchr(path, '/');

    return slash ? slash + 1 : path;
}

void sh_manual_options(const struct sh_state *state, const char *command,
    const char *subcommand, const char *prefix, struct sh_candidates *list)
{
    char *source = NULL;

    command = last_part(command);
    if (!*command)
        return;
    if (subcommand && *subcommand && !strchr(subcommand, '/')) {
        struct sh_text name = {0};

        sh_text_append(&name, command, strlen(command));
        sh_text_append(&name, "-", 1);
        sh_text_append(&name, subcommand, strlen(subcommand));
        if (!name.failed)
            source = page_of(state, name.data);
        free(name.data);
    }
    if (!source)
        source = page_of(state, command);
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
    struct subcommands wanted = {last_part(command), prefix, list};

    if (*wanted.command)
        visit_directories(state, add_subcommands, &wanted);
}
