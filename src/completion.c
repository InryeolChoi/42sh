#include "completion.h"
#include "alias.h"
#include "arguments.h"
#include "builtins.h"
#include "candidates.h"
#include "function.h"
#include "position.h"
#include "quote.h"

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

struct word {
    size_t begin;
    size_t length; /* 0 if there is none. */
};

/* The words of the command up to the cursor, as far as they matter there. */
struct words {
    struct word command;
    struct word operand;  /* The first that is no option. */
    struct word previous; /* The last one, if that is not the command. */
    bool options_ended;
};

struct place {
    enum subject subject;
    size_t begin;  /* Of the word, or its last part, or of the name of the variable. */
    char quote;    /* The one that is open at the cursor, or 0. */
    bool command;  /* The word names a command. */
    bool braced;
    struct words before;
};

/*
 * An open construct: 0 for the text itself, '(' for a subshell or substitution
 * and '`', which hold commands; '"', '{' for ${ and 'A' for arithmetic.
 */
struct frame {
    char kind;
    struct sh_position place;
    struct words words;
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

/* Note a word that ends in front of the cursor, with its role. */
static void note_word(struct words *words, const char *text, struct word word,
    enum sh_role role)
{
    const char *data = text + word.begin;

    if (role == SH_ROLE_RESERVED) {
        *words = (struct words){0};
    } else if (role == SH_ROLE_NAME) {
        if (assignment_length(data) == 0)
            *words = (struct words){.command = word};
    } else if (words->command.length > 0) {
        words->previous = word;
        if (word.length == 2 && memcmp(data, "--", 2) == 0) {
            words->options_ended = true;
        } else if (words->operand.length == 0 && (*data != '-' || words->options_ended)) {
            char *command = strndup(text + words->command.begin, words->command.length);

            /* That of "env a=b command" is the command. */
            if (command && sh_argument_runs_command(command)) {
                if (assignment_length(data) == 0)
                    *words = (struct words){.command = word};
            } else {
                words->operand = word;
            }
            free(command);
        }
    }
}

static void end_word(struct scanner *sc)
{
    struct frame *frame = &sc->frames[sc->depth];
    const char *word = sc->text + frame->word;
    size_t length = sc->at - frame->word;
    char next = sc->text[sc->at];
    bool number = (next == '<' || next == '>') && strspn(word, "0123456789") >= length;

    if (!frame->in_word)
        return;
    if (!number && !frame->place.operand)
        note_word(&frame->words, sc->text, (struct word){frame->word, length},
            sh_position_role(&frame->place, word, length));
    frame->in_word = false;
    frame->no_file = false;
    sh_position_word(&frame->place, word, length, number);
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

/* Go past an operator that ends a command. */
static void end_command(struct frame *frame, enum sh_token_kind kind)
{
    frame->words = (struct words){0};
    sh_position_operator(&frame->place, kind);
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
        if (!single_quotes || text[1] != '\'')
            return scan_dollar(sc);
        /* Names are not completed in such quotes. */
        end = sh_dollar_quote_end(text + 2);
        if (!end)
            return false;
        sc->at += (size_t)(end - text);
        return true;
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
        sc->at += text[1] == *text || text[1] == '&'
            || (text[1] == (*text == '<' ? '>' : '|'));
        sc->at += frame->no_file && text[2] == '-';
        break;
    case '(':
        end_command(frame, SH_OPEN);
        if (sh_position_in_pattern(&frame->place))
            break;
        sc->at--;
        return enter(sc, '(', 1);
    case ')':
        if (frame->kind == '(' && !sh_position_in_pattern(&frame->place))
            frame = &sc->frames[--sc->depth];
        if (!frame->in_word)
            end_command(frame, SH_CLOSE);
        break;
    case ';':
        if (text[1] == ';' || text[1] == '&') {
            sc->at++;
            end_command(frame, SH_DSEMI);
        } else {
            end_command(frame, SH_SEMI);
        }
        break;
    case '\n':
        end_command(frame, SH_NEWLINE);
        break;
    default:
        end_command(frame, *text == '|' ? SH_PIPE : SH_AMP);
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
        /* The file of a redirection is not for the command. */
        if (!frame->place.operand)
            sc.place.before = frame->words;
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
static bool add_home(struct sh_text *out, const char **word)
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
        sh_text_append(out, home, strlen(home));
        *word += length + 1;
    }
    free(user);
    return found && home;
}

/*
 * Remove the quotes from a word and replace its variables. False if it has other
 * expansions, which must not be run for a completion. The text after the last
 * unquoted separator is what counts; cut receives where that begins in the result,
 * and part, unless null, where in the word.
 */
static bool interpret(const char *word, const char *separators, struct sh_text *out,
    size_t *cut, const char **part)
{
    char quote = 0;
    bool start = true;

    *cut = 0;
    if (part)
        *part = word;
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
            sh_text_append(out, &c, 1);
        } else if (c == '"' || (c == '\'' && !quote)) {
            quote = c;
        } else if (c == '\\') {
            if (*word == '\n') {
                word++;
                continue;
            }
            if (!quote || strchr("\"\\$`", *word))
                c = *word++;
            sh_text_append(out, &c, 1);
        } else if (c == '`' || ((c == '<' || c == '>') && !quote)) {
            return false;
        } else if (c == '$' && !quote && *word == '\'') {
            word++;
            while (sh_dollar_quote_next(&word, &c))
                sh_text_append(out, &c, 1);
            if (!*word++)
                return false;
        } else if (c == '$') {
            bool braced = *word == '{';
            size_t length = name_length(word + braced);
            const char *value;

            if (length == 0 || (braced && word[1 + length] != '}'))
                return false;
            value = value_of(word + braced, length);
            if (value)
                sh_text_append(out, value, strlen(value));
            word += length + (braced ? 2 : 0);
        } else {
            sh_text_append(out, &c, 1);
            if (!quote && strchr(separators, c)) {
                *cut = out->length;
                if (part)
                    *part = word;
                start = true;
            }
        }
    }
    sh_text_append(out, "", 0);
    return !out->failed;
}

/* Candidates */

enum files {
    ANY_FILE,
    PATH_TO_PROGRAM, /* Also directories, on the way to one. */
    PROGRAM,
    DIRECTORY
};

/* The entries of a directory, with a slash if they are directories themselves. */
static void add_files(struct sh_candidates *list, const char *directory,
    const char *prefix, enum files wanted)
{
    DIR *stream = opendir(directory);
    struct dirent *entry;

    if (!stream)
        return;
    while ((entry = readdir(stream)) != NULL) {
        const char *name = entry->d_name;
        struct sh_text path = {0};
        struct stat info;
        bool known;

        if (!sh_starts_with(name, prefix) || (*name == '.' && *prefix != '.')
            || strcmp(name, ".") == 0
            || (strcmp(name, "..") == 0 && strcmp(prefix, "..") != 0))
            continue;
        sh_text_append(&path, directory, strlen(directory));
        sh_text_append(&path, "/", 1);
        sh_text_append(&path, name, strlen(name));
        known = !path.failed && stat(path.data, &info) == 0;
        if (known && S_ISDIR(info.st_mode)) {
            if (wanted != PROGRAM)
                sh_candidates_add(list, name, "/");
        } else if (wanted == ANY_FILE
            || (wanted != DIRECTORY && known && S_ISREG(info.st_mode) && access(path.data, X_OK) == 0)) {
            sh_candidates_add(list, name, "");
        }
        free(path.data);
    }
    closedir(stream);
}

static void add_path(struct sh_candidates *list, const char *path, enum files wanted)
{
    const char *slash = strrchr(path, '/');
    char *directory;

    if (!slash) {
        add_files(list, ".", path, wanted);
        return;
    }
    directory = strndup(path, (size_t)(slash - path) + 1);
    if (directory)
        add_files(list, directory, slash + 1, wanted);
    free(directory);
}

static void add_commands(struct sh_candidates *list, const char *prefix)
{
    const char *path = value_of("PATH", 4);
    const char *name;

    sh_candidates_add_matching(list, sh_builtin_names(), prefix);
    for (size_t i = 0; (name = sh_function_name(i)) != NULL; i++) {
        if (sh_starts_with(name, prefix))
            sh_candidates_add(list, name, "");
    }
    for (size_t i = 0; (name = sh_alias_name(i)) != NULL; i++) {
        if (sh_starts_with(name, prefix))
            sh_candidates_add(list, name, "");
    }
    if (!path)
        path = "/usr/bin:/bin";
    for (;;) {
        size_t length = strcspn(path, ":");
        char *directory = length ? strndup(path, length) : strdup(".");

        if (directory)
            add_files(list, directory, prefix, PROGRAM);
        free(directory);
        if (!path[length])
            break;
        path += length + 1;
    }
}

/* The line */

/* Append text so that the shell reads it as it is behind an open quote. */
static void add_quoted(struct sh_text *out, const char *data, size_t length, char quote)
{
    for (size_t i = 0; i < length; i++) {
        char c = data[i];

        if (quote == '\'') {
            if (c == '\'')
                sh_text_append(out, "'\\''", 4);
            else
                sh_text_append(out, &c, 1);
        } else if (quote == '"') {
            /* A backslash would hide "!" from the history but stay itself. */
            if (c == '!') {
                sh_text_append(out, "\"'!'\"", 5);
                continue;
            }
            if (strchr("\"\\$`", c))
                sh_text_append(out, "\\", 1);
            sh_text_append(out, &c, 1);
        } else if (c == '\n') {
            sh_text_append(out, "'\n'", 3);
        } else {
            if (strchr(" \t\"'\\$`*?[]#~(){}<>|&;!", c))
                sh_text_append(out, "\\", 1);
            sh_text_append(out, &c, 1);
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
    struct sh_text text = {0};

    add_quoted(&text, data, length, quote);
    if (!text.failed && text.length > 0)
        rl_insert_text(text.data);
    free(text.data);
    return !text.failed;
}

/*
 * Quote each "!" that is typed in the word from begin on: it belongs to a name,
 * and the history would take it for an event. Earlier lines are through with that.
 */
static void quote_typed(const char *text, size_t begin)
{
    size_t line = strlen(earlier);
    int left = rl_point;
    char quote = 0;

    for (size_t i = begin; text[i]; i++) {
        char c = text[i];

        if (c == '\\' && quote != '\'') {
            if (!text[++i])
                break;
        } else if (c == quote) {
            quote = 0;
        } else if (!quote && c == '$' && text[i + 1] == '\'') {
            const char *end = sh_dollar_quote_end(text + i + 2);

            if (!end)
                break;
            i = (size_t)(end - text) - 1;
        } else if (!quote && (c == '\'' || c == '"')) {
            quote = c;
        } else if (c == '!' && quote != '\'' && i >= line) {
            /* What is behind it stays as long as it is. */
            int behind = left - (int)(i - line);

            rl_point -= behind;
            rl_insert_text(quote ? "\"'" : "\\");
            rl_point++;
            if (quote)
                rl_insert_text("'\"");
            rl_point += behind - 1;
        }
    }
}

static void show(struct sh_candidates *list)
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

/* The value of a word before the cursor, or null if that is not known. */
static char *word_value(const char *text, struct word word)
{
    struct sh_text value = {0};
    char *copy;
    size_t cut;

    if (word.length == 0)
        return NULL;
    copy = strndup(text + word.begin, word.length);
    if (!copy || !interpret(copy, "", &value, &cut, NULL)) {
        free(value.data);
        value.data = NULL;
    }
    free(copy);
    return value.data;
}

/* The command that an alias stands for, as far as its value begins with one. */
static char *command_behind(char *command)
{
    /* Aliases can lead to each other in a circle. */
    for (int i = 0; command && i < 16; i++) {
        const char *value = sh_alias_find(command);
        size_t length = value ? strcspn(value, " \t\n;&|<>()$`\"'\\") : 0;
        char *next;

        if (length == 0 || strncmp(command, value, length + 1) == 0)
            break;
        next = strndup(value, length);
        free(command);
        command = next;
    }
    return command;
}

/* Add what the command takes as an argument. */
static enum sh_argument_kind add_arguments(struct sh_candidates *list, const char *text,
    const struct words *before, const char *word)
{
    enum sh_argument_kind kind = SH_ARGUMENT_FILE;
    char *command = command_behind(word_value(text, before->command));
    char *operand = word_value(text, before->operand);
    char *previous = word_value(text, before->previous);

    /* What a function takes is not known. */
    if (command && !sh_function_find(command))
        kind = sh_argument_complete(shell, &(struct sh_argument){
            .command = command, .operand = operand, .previous = previous, .word = word,
            .options_ended = before->options_ended}, list);
    free(command);
    free(operand);
    free(previous);
    return kind;
}

/* The files and commands that word can stand for. */
static void add_kind(struct sh_candidates *list, enum sh_argument_kind kind,
    const char *word)
{
    switch (kind) {
    case SH_ARGUMENT_COMMAND:
        if (strchr(word, '/'))
            add_path(list, word, PATH_TO_PROGRAM);
        else
            add_commands(list, word);
        break;
    case SH_ARGUMENT_FILE:
        add_path(list, word, ANY_FILE);
        break;
    case SH_ARGUMENT_DIRECTORY:
        add_path(list, word, DIRECTORY);
        break;
    case SH_ARGUMENT_LISTED:
        break;
    }
}

/*
 * Collect the candidates. Returns the part of them that is typed already, and in
 * place where in the text the word that they stand for begins.
 */
static char *collect(const char *text, struct place *place, struct sh_candidates *list)
{
    const char *word = text + place->begin;
    const char *separators = "";
    enum sh_argument_kind kind = SH_ARGUMENT_FILE;
    struct sh_text value = {0};
    const char *slash = NULL;
    const char *part;
    size_t cut;
    char *typed;

    if (place->subject == VARIABLE) {
        for (const struct sh_var *var = shell->vars; var; var = var->next) {
            if (sh_starts_with(var->name, word))
                sh_candidates_add(list, var->name, "");
        }
        return strdup(word);
    }
    if (assignment_length(word)) {
        word += assignment_length(word);
        separators = ":";
    } else if (place->command) {
        kind = SH_ARGUMENT_COMMAND;
    }
    if (!interpret(word, separators, &value, &cut, &part)) {
        free(value.data);
        return NULL;
    }
    if (kind == SH_ARGUMENT_FILE && !*separators && place->before.command.length > 0)
        kind = add_arguments(list, text, &place->before, value.data);
    add_kind(list, kind, value.data + cut);
    /* As in --file=name. */
    if (list->count == 0 && kind == SH_ARGUMENT_FILE && !*separators) {
        free(value.data);
        value = (struct sh_text){0};
        if (!interpret(word, "=", &value, &cut, &part)) {
            free(value.data);
            return NULL;
        }
        if (cut > 0)
            add_path(list, value.data + cut, ANY_FILE);
    }
    if (kind != SH_ARGUMENT_LISTED)
        slash = strrchr(value.data + cut, '/');
    typed = strdup(slash ? slash + 1 : value.data + cut);
    place->begin = (size_t)(part - text);
    free(value.data);
    return typed;
}

/* Does more belong to the word behind this candidate? */
static bool goes_on(const char *candidate)
{
    size_t length = strlen(candidate);
    char last = length > 0 ? candidate[length - 1] : 0;

    /* A directory, or an option like --file=. */
    return last == '/' || (last == '=' && *candidate == '-');
}

static int complete(bool only_show)
{
    struct sh_candidates list = {0};
    struct sh_text text = {0};
    struct place place;
    char *typed = NULL;
    bool inserted = false;

    sh_text_append(&text, earlier, strlen(earlier));
    sh_text_append(&text, rl_line_buffer, (size_t)rl_point);
    if (!text.failed) {
        place = find_place(text.data);
        if (place.subject != NOTHING)
            typed = collect(text.data, &place, &list);
    }
    if (!typed || list.failed || list.count == 0) {
        free(text.data);
        free(typed);
        sh_candidates_free(&list);
        return rl_ding();
    }
    sh_candidates_sort(&list);
    if (!only_show) {
        size_t known = strlen(typed);
        size_t common = sh_candidates_common(&list);

        rl_begin_undo_group();
        if (place.subject == WORD)
            quote_typed(text.data, place.begin);
        if (common > known)
            inserted = insert(list.words[0] + known, common - known, place.quote);
        if (list.count == 1 && !goes_on(list.words[0])) {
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
    free(text.data);
    free(typed);
    sh_candidates_free(&list);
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
