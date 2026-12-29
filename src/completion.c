#include "completion.h"
#include "alias.h"
#include "builtins.h"
#include "function.h"
#include "position.h"

#include <ctype.h>
#include <dirent.h>
#include <pwd.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <readline/readline.h>

#define MAX_NESTING 64

static const struct sh_state *shell;
static const char *earlier = "";

/* Text */

struct text {
    char *data;
    size_t length;
    size_t capacity;
    bool failed;
};

static void append(struct text *text, const char *data, size_t length)
{
    if (text->failed)
        return;
    if (length >= text->capacity - text->length || !text->data) {
        size_t capacity = (text->length + length + 1) * 2;
        char *grown = realloc(text->data, capacity);

        if (!grown) {
            text->failed = true;
            return;
        }
        text->data = grown;
        text->capacity = capacity;
    }
    memcpy(text->data + text->length, data, length);
    text->length += length;
    text->data[text->length] = '\0';
}

static size_t name_length(const char *text)
{
    size_t length = 0;

    if (!isalpha((unsigned char)*text) && *text != '_')
        return 0;
    while (isalnum((unsigned char)text[length]) || text[length] == '_')
        length++;
    return length;
}

/* The length of the "name=" that a word begins with, or 0. */
static size_t assignment_length(const char *word)
{
    size_t length = name_length(word);

    return length > 0 && word[length] == '=' ? length + 1 : 0;
}

/* Where the cursor is */

enum subject { NOTHING, WORD, VARIABLE };

struct place {
    enum subject subject;
    size_t begin;  /* Of the word or of the name of the variable. */
    char quote;    /* The one that is open at the cursor, or 0. */
    bool command;  /* The word names a command. */
    bool braced;
};

/*
 * An open construct: 0 for the text itself, '(' for a subshell or substitution
 * and '`', which hold commands; '"', '{' for ${ and 'A' for arithmetic.
 */
struct frame {
    char kind;
    struct sh_position place;
    bool no_file; /* The next word is the end of a here-document. */
    bool in_word;
    size_t word;
    size_t parens;
};

struct scanner {
    const char *text;
    size_t at;
    struct frame frames[MAX_NESTING];
    size_t depth; /* The index of the innermost frame. */
    struct place place;
};

static bool holds_commands(const struct frame *frame)
{
    return frame->kind == 0 || frame->kind == '(' || frame->kind == '`';
}

static bool enter(struct scanner *sc, char kind, size_t length)
{
    if (sc->depth + 1 == MAX_NESTING)
        return false;
    sc->frames[++sc->depth] = (struct frame){.kind = kind, .place = SH_POSITION_START};
    sc->at += length;
    return true;
}

static void begin_word(struct scanner *sc)
{
    struct frame *frame = &sc->frames[sc->depth];

    if (holds_commands(frame) && !frame->in_word) {
        frame->in_word = true;
        frame->word = sc->at;
    }
}

static void end_word(struct scanner *sc)
{
    struct frame *frame = &sc->frames[sc->depth];
    const char *word = sc->text + frame->word;
    size_t length = sc->at - frame->word;
    char next = sc->text[sc->at];

    if (!frame->in_word)
        return;
    frame->in_word = false;
    frame->no_file = false;
    sh_position_word(&frame->place, word, length,
        (next == '<' || next == '>') && strspn(word, "0123456789") >= length);
}

/* Go past a "$". False if the cursor is in the name of a variable. */
static bool scan_dollar(struct scanner *sc)
{
    const char *text = sc->text + sc->at;
    bool braced = text[1] == '{';
    size_t name = braced ? 2 : 1;
    size_t length;

    if (text[1] == '(') {
        bool arithmetic = text[2] == '(';

        return enter(sc, arithmetic ? 'A' : '(', arithmetic ? 3 : 2);
    }
    if (braced && text[name] == '#')
        name++;
    length = name_length(text + name);
    if (!text[name + length]) {
        sc->place = (struct place){
            .subject = VARIABLE, .begin = sc->at + name, .braced = braced,
        };
        return false;
    }
    if (braced)
        return enter(sc, '{', name + length);
    sc->at += name + length;
    /* A special or positional parameter. */
    if (length == 0 && strchr("0123456789?!$#@*-", *(sc->text + sc->at)))
        sc->at++;
    return true;
}

/* What means the same in every construct. False ends the scan. */
static bool scan_inside(struct scanner *sc, bool single_quotes)
{
    const char *text = sc->text + sc->at;
    const char *end;

    switch (*text) {
    case '\\':
        /* The cursor is behind a backslash: what it quotes is not there yet. */
        if (!text[1])
            return false;
        sc->at += 2;
        return true;
    case '$':
        return scan_dollar(sc);
    case '`':
        for (size_t i = sc->depth; i > 0; i--) {
            if (sc->frames[i].kind == '`') {
                sc->depth = i - 1;
                sc->at++;
                return true;
            }
        }
        return enter(sc, '`', 1);
    case '\'':
        if (!single_quotes)
            break;
        end = strchr(text + 1, '\'');
        if (!end) {
            if (holds_commands(&sc->frames[sc->depth]))
                sc->place = (struct place){.subject = WORD, .quote = '\''};
            return false;
        }
        sc->at += (size_t)(end - text) + 1;
        return true;
    case '"':
        return enter(sc, '"', 1);
    }
    sc->at++;
    return true;
}

static bool scan_command(struct scanner *sc)
{
    struct frame *frame = &sc->frames[sc->depth];
    const char *text = sc->text + sc->at;

    if (text[0] == '\\' && text[1] == '\n') {
        sc->at += 2;
        return true;
    }
    if (*text == '#' && !frame->in_word) {
        const char *end = strchr(text, '\n');

        if (!end)
            return false;
        sc->at += (size_t)(end - text);
        return true;
    }
    if ((*text == '<' || *text == '>') && text[1] == '(') {
        begin_word(sc);
        return enter(sc, '(', 2);
    }
    if (*text == '`' && frame->kind == '`')
        end_word(sc);
    if (!strchr(" \t\n;&|<>()", *text)) {
        if (*text != '`' || frame->kind != '`')
            begin_word(sc);
        return scan_inside(sc, true);
    }
    end_word(sc);
    sc->at++;
    switch (*text) {
    case ' ':
    case '\t':
        break;
    case '<':
    case '>':
        sh_position_operator(&frame->place, SH_OUT);
        frame->no_file = text[0] == '<' && text[1] == '<';
        sc->at += text[1] == *text || text[1] == '&';
        sc->at += frame->no_file && text[2] == '-';
        break;
    case '(':
        sh_position_operator(&frame->place, SH_OPEN);
        if (sh_position_in_pattern(&frame->place))
            break;
        sc->at--;
        return enter(sc, '(', 1);
    case ')':
        if (frame->kind == '(' && !sh_position_in_pattern(&frame->place))
            frame = &sc->frames[--sc->depth];
        if (!frame->in_word)
            sh_position_operator(&frame->place, SH_CLOSE);
        break;
    case ';':
        sc->at += text[1] == ';';
        sh_position_operator(&frame->place, text[1] == ';' ? SH_DSEMI : SH_SEMI);
        break;
    case '\n':
        sh_position_operator(&frame->place, SH_NEWLINE);
        break;
    default:
        sh_position_operator(&frame->place, *text == '|' ? SH_PIPE : SH_AMP);
    }
    return true;
}

static struct place find_place(const char *text)
{
    struct scanner sc = {.text = text, .frames = {{.place = SH_POSITION_START}}};
    const struct frame *frame;
    bool open_end = true;

    while (open_end && text[sc.at]) {
        char c = text[sc.at];

        frame = &sc.frames[sc.depth];
        if (holds_commands(frame)) {
            open_end = scan_command(&sc);
        } else if ((c == '"' && frame->kind == '"') || (c == '}' && frame->kind == '{')) {
            sc.depth--;
            sc.at++;
        } else if (frame->kind == 'A' && (c == '(' || c == ')')) {
            struct frame *arithmetic = &sc.frames[sc.depth];

            sc.at++;
            if (c == '(') {
                arithmetic->parens++;
            } else if (arithmetic->parens > 0) {
                arithmetic->parens--;
            } else {
                sc.depth--;
                sc.at += text[sc.at] == ')';
            }
        } else {
            open_end = scan_inside(&sc, frame->kind == '{' && sc.frames[sc.depth - 1].kind != '"');
        }
    }
    frame = &sc.frames[sc.depth];
    if (open_end) {
        sc.place.subject = WORD;
        if (frame->kind == '"') {
            sc.place.quote = '"';
            frame--;
        }
        if (!holds_commands(frame))
            sc.place.subject = NOTHING;
    }
    if (sc.place.subject == WORD) {
        sc.place.begin = frame->in_word ? frame->word : sc.at;
        sc.place.command = sh_position_role(&frame->place, text + sc.place.begin,
            strlen(text + sc.place.begin)) != SH_ROLE_OTHER;
        if (frame->no_file)
            sc.place.subject = NOTHING;
    }
    return sc.place;
}

/* What a word stands for */

static const char *value_of(const char *name, size_t length)
{
    char *copy = strndup(name, length);
    const struct sh_var *var = copy ? sh_var_find(shell, copy) : NULL;

    free(copy);
    return var && var->has_value ? var->value : NULL;
}

/* Go past the user of a "~/" or "~user/" and append the directory. */
static bool add_home(struct text *out, const char **word)
{
    size_t length = strcspn(*word + 1, "/");
    const char *home = value_of("HOME", 4);
    char *user = strndup(*word + 1, length);
    const struct passwd *entry = NULL;
    bool found = user && (*word)[length + 1] == '/';

    if (found && (*user || !home)) {
        entry = *user ? getpwnam(user) : getpwuid(getuid());
        home = entry ? entry->pw_dir : NULL;
    }
    if (found && home) {
        append(out, home, strlen(home));
        *word += length + 1;
    }
    free(user);
    return found && home;
}

/*
 * Remove the quotes from a word and replace its variables. False if it has other
 * expansions, which must not be run for a completion. The text after the last
 * unquoted separator is what counts; cut receives where that begins in the result.
 */
static bool interpret(const char *word, const char *separators, struct text *out,
    size_t *cut)
{
    char quote = 0;
    bool start = true;

    *cut = 0;
    while (*word) {
        char c = *word;

        if (start && c == '~' && add_home(out, &word)) {
            start = false;
            continue;
        }
        start = false;
        word++;
        if (c == quote) {
            quote = 0;
        } else if (quote == '\'') {
            append(out, &c, 1);
        } else if (c == '"' || (c == '\'' && !quote)) {
            quote = c;
        } else if (c == '\\') {
            if (*word == '\n') {
                word++;
                continue;
            }
            if (!quote || strchr("\"\\$`", *word))
                c = *word++;
            append(out, &c, 1);
        } else if (c == '`' || ((c == '<' || c == '>') && !quote)) {
            return false;
        } else if (c == '$') {
            bool braced = *word == '{';
            size_t length = name_length(word + braced);
            const char *value;

            if (length == 0 || (braced && word[1 + length] != '}'))
                return false;
            value = value_of(word + braced, length);
            if (value)
                append(out, value, strlen(value));
            word += length + (braced ? 2 : 0);
        } else {
            append(out, &c, 1);
            if (!quote && strchr(separators, c)) {
                *cut = out->length;
                start = true;
            }
        }
    }
    append(out, "", 0);
    return !out->failed;
}

/* Candidates */

struct candidates {
    char **words;
    size_t count;
    size_t capacity;
    bool failed;
};

static void drop(struct candidates *list)
{
    for (size_t i = 0; i < list->count; i++)
        free(list->words[i]);
    free(list->words);
    *list = (struct candidates){0};
}

static bool starts_with(const char *word, const char *prefix)
{
    return strncmp(word, prefix, strlen(prefix)) == 0;
}

static void add(struct candidates *list, const char *word, const char *end)
{
    struct text copy = {0};

    if (list->failed)
        return;
    /* One more for the null that ends the list, and one for the common part. */
    if (list->count + 2 >= list->capacity) {
        size_t capacity = list->capacity ? list->capacity * 2 : 32;
        char **grown = realloc(list->words, capacity * sizeof *grown);

        if (!grown) {
            list->failed = true;
            return;
        }
        list->words = grown;
        list->capacity = capacity;
    }
    append(&copy, word, strlen(word));
    append(&copy, end, strlen(end));
    if (copy.failed) {
        free(copy.data);
        list->failed = true;
        return;
    }
    list->words[list->count++] = copy.data;
}

/* The entries of a directory, with a slash if they are directories themselves. */
static void add_files(struct candidates *list, const char *directory,
    const char *prefix, bool programs, bool directories)
{
    DIR *stream = opendir(directory);
    struct dirent *entry;

    if (!stream)
        return;
    while ((entry = readdir(stream)) != NULL) {
        const char *name = entry->d_name;
        struct text path = {0};
        struct stat info;
        bool known;

        if (!starts_with(name, prefix) || (*name == '.' && *prefix != '.')
            || strcmp(name, ".") == 0
            || (strcmp(name, "..") == 0 && strcmp(prefix, "..") != 0))
            continue;
        append(&path, directory, strlen(directory));
        append(&path, "/", 1);
        append(&path, name, strlen(name));
        known = !path.failed && stat(path.data, &info) == 0;
        if (known && S_ISDIR(info.st_mode)) {
            if (directories)
                add(list, name, "/");
        } else if (!programs
            || (known && S_ISREG(info.st_mode) && access(path.data, X_OK) == 0)) {
            add(list, name, "");
        }
        free(path.data);
    }
    closedir(stream);
}

static void add_path(struct candidates *list, const char *path, bool programs)
{
    const char *slash = strrchr(path, '/');
    char *directory;

    if (!slash) {
        add_files(list, ".", path, programs, true);
        return;
    }
    directory = strndup(path, (size_t)(slash - path) + 1);
    if (directory)
        add_files(list, directory, slash + 1, programs, true);
    free(directory);
}

static void add_commands(struct candidates *list, const char *prefix)
{
    const char *path = value_of("PATH", 4);
    const char *const *names = sh_builtin_names();
    const char *name;

    for (; *names; names++) {
        if (starts_with(*names, prefix))
            add(list, *names, "");
    }
    for (size_t i = 0; (name = sh_function_name(i)) != NULL; i++) {
        if (starts_with(name, prefix))
            add(list, name, "");
    }
    for (size_t i = 0; (name = sh_alias_name(i)) != NULL; i++) {
        if (starts_with(name, prefix))
            add(list, name, "");
    }
    if (!path)
        path = "/usr/bin:/bin";
    for (;;) {
        size_t length = strcspn(path, ":");
        char *directory = length ? strndup(path, length) : strdup(".");

        if (directory)
            add_files(list, directory, prefix, true, false);
        free(directory);
        if (!path[length])
            break;
        path += length + 1;
    }
}

static int by_name(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

static void sort(struct candidates *list)
{
    size_t kept = 0;

    if (list->count == 0)
        return;
    qsort(list->words, list->count, sizeof *list->words, by_name);
    for (size_t i = 1; i < list->count; i++) {
        if (strcmp(list->words[kept], list->words[i]) == 0)
            free(list->words[i]);
        else
            list->words[++kept] = list->words[i];
    }
    list->count = kept + 1;
}

/* How many bytes all have in common, without a part of a character. */
static size_t common_length(const struct candidates *list)
{
    const char *first = list->words[0];
    size_t length = strlen(first);

    for (size_t i = 1; i < list->count; i++) {
        size_t same = 0;

        while (same < length && first[same] == list->words[i][same])
            same++;
        if (same < length) {
            /* A byte of UTF-8 that continues a character is 10xxxxxx. */
            while (same > 0 && (((unsigned char)first[same] & 0xC0) == 0x80
                || ((unsigned char)list->words[i][same] & 0xC0) == 0x80))
                same--;
            length = same;
        }
    }
    return length;
}

/* The line */

/* Append text so that the shell reads it as it is behind an open quote. */
static void add_quoted(struct text *out, const char *data, size_t length, char quote)
{
    for (size_t i = 0; i < length; i++) {
        char c = data[i];

        if (quote == '\'') {
            if (c == '\'')
                append(out, "'\\''", 4);
            else
                append(out, &c, 1);
        } else if (quote == '"') {
            /* A backslash would hide "!" from the history but stay itself. */
            if (c == '!') {
                append(out, "\"'!'\"", 5);
                continue;
            }
            if (strchr("\"\\$`", c))
                append(out, "\\", 1);
            append(out, &c, 1);
        } else if (c == '\n') {
            append(out, "'\n'", 3);
        } else {
            if (strchr(" \t\"'\\$`*?[]#~(){}<>|&;!", c))
                append(out, "\\", 1);
            append(out, &c, 1);
        }
    }
}

/* Insert what is to stand at the cursor once, also if it stands there. */
static void insert_once(char c)
{
    if (rl_point < rl_end && rl_line_buffer[rl_point] == c) {
        rl_point++;
    } else {
        const char text[] = {c, '\0'};

        rl_insert_text(text);
    }
}

static bool insert(const char *data, size_t length, char quote)
{
    struct text text = {0};

    add_quoted(&text, data, length, quote);
    if (!text.failed && text.length > 0)
        rl_insert_text(text.data);
    free(text.data);
    return !text.failed;
}

static void show(struct candidates *list)
{
    int point = rl_point;
    size_t widest = 0;

    for (size_t i = 0; i < list->count; i++) {
        size_t width = strlen(list->words[i]);

        if (width > widest)
            widest = width;
    }
    if (list->count > INT32_MAX || widest > INT32_MAX)
        return;
    rl_point = rl_end;
    rl_redisplay();
    if (rl_completion_query_items > 0
        && list->count >= (size_t)rl_completion_query_items) {
        int key;

        fprintf(rl_outstream, "\nDisplay all %zu possibilities? (y or n)", list->count);
        fflush(rl_outstream);
        do {
            key = rl_read_key();
        } while (key > 0 && !strchr("yYnN \b\177\003\007\r\n", key));
        if (key <= 0 || !strchr("yY ", key)) {
            rl_point = point;
            rl_crlf();
            rl_forced_update_display();
            return;
        }
    }
    /* Readline wants the common part first and a null at the end. */
    memmove(list->words + 1, list->words, list->count * sizeof *list->words);
    list->words[0] = "";
    list->words[list->count + 1] = NULL;
    rl_filename_completion_desired = 0;
    rl_display_match_list(list->words, (int)list->count, (int)widest);
    memmove(list->words, list->words + 1, list->count * sizeof *list->words);
    rl_point = point;
    rl_forced_update_display();
}

static bool is_on(const char *variable)
{
    const char *value = rl_variable_value(variable);

    return value && strcmp(value, "on") == 0;
}

/* Collect the candidates. Returns the part of them that is typed already. */
static char *collect(const char *text, struct place *place, struct candidates *list)
{
    const char *word = text + place->begin;
    const char *separators = "";
    struct text value = {0};
    const char *slash;
    size_t cut;
    char *typed;

    if (place->subject == VARIABLE) {
        for (const struct sh_var *var = shell->vars; var; var = var->next) {
            if (starts_with(var->name, word))
                add(list, var->name, "");
        }
        return strdup(word);
    }
    if (assignment_length(word)) {
        word += assignment_length(word);
        separators = ":";
        place->command = false;
    }
    if (!interpret(word, separators, &value, &cut)) {
        free(value.data);
        return NULL;
    }
    if (place->command && !strchr(value.data, '/')) {
        add_commands(list, value.data);
    } else {
        add_path(list, value.data + cut, place->command);
        /* As in --file=name. */
        if (list->count == 0 && !place->command && !*separators) {
            free(value.data);
            value = (struct text){0};
            if (!interpret(word, "=", &value, &cut)) {
                free(value.data);
                return NULL;
            }
            if (cut > 0)
                add_path(list, value.data + cut, false);
        }
    }
    slash = strrchr(value.data + cut, '/');
    typed = strdup(slash ? slash + 1 : value.data + cut);
    free(value.data);
    return typed;
}

static int complete(bool only_show)
{
    struct candidates list = {0};
    struct text text = {0};
    struct place place;
    char *typed = NULL;
    bool inserted = false;

    append(&text, earlier, strlen(earlier));
    append(&text, rl_line_buffer, (size_t)rl_point);
    if (!text.failed) {
        place = find_place(text.data);
        if (place.subject != NOTHING)
            typed = collect(text.data, &place, &list);
    }
    free(text.data);
    if (!typed || list.failed || list.count == 0) {
        free(typed);
        drop(&list);
        return rl_ding();
    }
    sort(&list);
    if (!only_show) {
        size_t known = strlen(typed);
        size_t common = common_length(&list);

        rl_begin_undo_group();
        if (common > known)
            inserted = insert(list.words[0] + known, common - known, place.quote);
        if (list.count == 1 && list.words[0][common - 1] != '/') {
            if (place.subject == VARIABLE) {
                if (place.braced)
                    insert_once('}');
            } else {
                if (place.quote)
                    insert_once(place.quote);
                insert_once(' ');
            }
        }
        rl_end_undo_group();
    }
    if (only_show || (list.count > 1 && !inserted && is_on("show-all-if-unmodified"))
        || (list.count > 1 && is_on("show-all-if-ambiguous")))
        show(&list);
    else if (list.count > 1)
        rl_ding();
    free(typed);
    drop(&list);
    return 0;
}

/* Where completion is off, its key stands for itself. */
static int insert_key(int count, int key)
{
    if (rl_get_keymap() == vi_movement_keymap)
        return rl_ding();
    return rl_insert(count, key);
}

static int show_key(int count, int key)
{
    if (rl_inhibit_completion)
        return insert_key(count, key);
    return complete(true);
}

static int complete_key(int count, int key)
{
    static char *line;
    static int point;
    /* The second time at the same place, show what there is. */
    bool again = rl_last_func == complete_key && line && point == rl_point
        && strcmp(line, rl_line_buffer) == 0;
    int result;

    if (rl_inhibit_completion)
        return insert_key(count, key);
    result = complete(again);
    free(line);
    line = strdup(rl_line_buffer);
    point = rl_point;
    return result;
}

void sh_completion_context(const char *before)
{
    earlier = before;
}

void sh_completion_install(const struct sh_state *state)
{
    Keymap maps[] = {emacs_standard_keymap, emacs_meta_keymap, vi_insertion_keymap,
        vi_movement_keymap};

    shell = state;
    rl_add_defun("complete", complete_key, -1);
    rl_add_defun("possible-completions", show_key, -1);
    for (size_t i = 0; i < sizeof maps / sizeof *maps; i++) {
        for (int key = 0; key < KEYMAP_SIZE; key++) {
            KEYMAP_ENTRY *entry = &maps[i][key];

            if (entry->type != ISFUNC)
                continue;
            if (entry->function == rl_possible_completions
                || (key == '=' && entry->function == rl_vi_complete))
                entry->function = show_key;
            else if (entry->function == rl_complete
                || (key == '\\' && entry->function == rl_vi_complete))
                entry->function = complete_key;
        }
    }
}
