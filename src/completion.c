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

static size_t variable_name_length(const char *text)
{
    size_t length = 0;

    if (!isalpha((unsigned char)*text) && *text != '_')
        return 0;
    while (isalnum((unsigned char)text[length]) || text[length] == '_')
        length++;
    return length;
}

static size_t assignment_prefix_length(const char *word)
{
    size_t length = variable_name_length(word);

    return length > 0 && word[length] == '=' ? length + 1 : 0;
}

enum subject { NOTHING, WORD, VARIABLE };

struct word {
    size_t begin;
    size_t length;
};

struct words {
    struct word command;
    struct word operand;
    struct word previous;
    bool options_ended;
};

struct place {
    enum subject subject;
    size_t begin;
    char quote;
    bool command;
    bool braced;
    struct words before;
};

struct frame {
    char kind;
    struct sh_position place;
    struct words words;
    bool no_file;
    bool in_word;
    size_t word;
    size_t parens;
};

struct scanner {
    const char *text;
    size_t at;
    struct frame frames[MAX_NESTING];
    size_t depth;
    struct place place;
};

static bool holds_commands(const struct frame *frame)
{
    return frame->kind == 0 || frame->kind == '(' || frame->kind == '`';
}

static bool enter_construct(struct scanner *scanner, char kind, size_t length)
{
    if (scanner->depth + 1 == MAX_NESTING)
        return false;
    scanner->frames[++scanner->depth] = (struct frame){.kind = kind, .place = SH_POSITION_START};
    scanner->at += length;
    return true;
}

static void begin_word(struct scanner *scanner)
{
    struct frame *frame = &scanner->frames[scanner->depth];

    if (holds_commands(frame) && !frame->in_word) {
        frame->in_word = true;
        frame->word = scanner->at;
    }
}

static void remember_word(struct words *words, const char *text, struct word word,
    enum sh_role role)
{
    const char *data = text + word.begin;

    if (role == SH_ROLE_RESERVED) {
        *words = (struct words){0};
    } else if (role == SH_ROLE_NAME) {
        if (assignment_prefix_length(data) == 0)
            *words = (struct words){.command = word};
    } else if (words->command.length > 0) {
        words->previous = word;
        if (word.length == 2 && memcmp(data, "--", 2) == 0) {
            words->options_ended = true;
        } else if (words->operand.length == 0 && (*data != '-' || words->options_ended)) {
            char *command = strndup(text + words->command.begin, words->command.length);

            if (command && sh_argument_runs_command(command)) {
                if (assignment_prefix_length(data) == 0)
                    *words = (struct words){.command = word};
            } else {
                words->operand = word;
            }
            free(command);
        }
    }
}

static void end_word(struct scanner *scanner)
{
    struct frame *frame = &scanner->frames[scanner->depth];
    const char *word = scanner->text + frame->word;
    size_t length = scanner->at - frame->word;
    char next = scanner->text[scanner->at];
    bool number = (next == '<' || next == '>') && strspn(word, "0123456789") >= length;

    if (!frame->in_word)
        return;
    if (!number && !frame->place.operand)
        remember_word(&frame->words, scanner->text, (struct word){frame->word, length},
            sh_position_word_role(&frame->place, word, length));
    frame->in_word = false;
    frame->no_file = false;
    sh_position_pass_word(&frame->place, word, length, number);
}

static bool scan_dollar(struct scanner *scanner)
{
    const char *text = scanner->text + scanner->at;
    bool braced = text[1] == '{';
    size_t name = braced ? 2 : 1;
    size_t length;

    if (text[1] == '(' && text[2] == '(')
        return enter_construct(scanner, 'A', 3);
    if (text[1] == '(')
        return enter_construct(scanner, '(', 2);
    if (braced && text[name] == '#')
        name++;
    length = variable_name_length(text + name);
    if (!text[name + length]) {
        scanner->place = (struct place){
            .subject = VARIABLE, .begin = scanner->at + name, .braced = braced,
        };
        return false;
    }
    if (braced)
        return enter_construct(scanner, '{', name + length);
    scanner->at += name + length;
    if (length == 0 && strchr("0123456789?!$#@*-", *(scanner->text + scanner->at)))
        scanner->at++;
    return true;
}

static void end_command(struct frame *frame, enum sh_token_kind kind)
{
    frame->words = (struct words){0};
    sh_position_pass_operator(&frame->place, kind);
}

static bool scan_common_syntax(struct scanner *scanner, bool single_quotes)
{
    const char *text = scanner->text + scanner->at;
    const char *end;

    switch (*text) {
    case '\\':
        if (!text[1])
            return false;
        scanner->at += 2;
        return true;
    case '$':
        if (!single_quotes || text[1] != '\'')
            return scan_dollar(scanner);
        end = sh_dollar_quote_end(text + 2);
        if (!end)
            return false;
        scanner->at += (size_t)(end - text);
        return true;
    case '`':
        for (size_t i = scanner->depth; i > 0; i--) {
            if (scanner->frames[i].kind == '`') {
                scanner->depth = i - 1;
                scanner->at++;
                return true;
            }
        }
        return enter_construct(scanner, '`', 1);
    case '\'':
        if (!single_quotes)
            break;
        end = strchr(text + 1, '\'');
        if (!end) {
            if (holds_commands(&scanner->frames[scanner->depth]))
                scanner->place = (struct place){.subject = WORD, .quote = '\''};
            return false;
        }
        scanner->at += (size_t)(end - text) + 1;
        return true;
    case '"':
        return enter_construct(scanner, '"', 1);
    }
    scanner->at++;
    return true;
}

static void scan_redirection(struct scanner *scanner, struct frame *frame)
{
    const char *text = scanner->text + scanner->at;
    bool heredoc = text[0] == '<' && text[1] == '<';

    sh_position_pass_operator(&frame->place, SH_OUT);
    frame->no_file = heredoc;
    scanner->at++;
    if (heredoc && text[2] == '-')
        scanner->at += 2;
    else if (text[1] == text[0] || text[1] == '&' || (text[0] == '<' && text[1] == '>')
        || (text[0] == '>' && text[1] == '|'))
        scanner->at++;
}

static bool scan_operator(struct scanner *scanner, struct frame *frame)
{
    const char *text = scanner->text + scanner->at;

    if (*text == '<' || *text == '>') {
        scan_redirection(scanner, frame);
        return true;
    }
    scanner->at++;
    switch (*text) {
    case ' ':
    case '\t':
        break;
    case '(':
        end_command(frame, SH_OPEN);
        if (sh_position_in_pattern(&frame->place))
            break;
        scanner->at--;
        return enter_construct(scanner, '(', 1);
    case ')':
        if (frame->kind == '(' && !sh_position_in_pattern(&frame->place))
            frame = &scanner->frames[--scanner->depth];
        if (!frame->in_word)
            end_command(frame, SH_CLOSE);
        break;
    case ';':
        if (text[1] == ';' || text[1] == '&') {
            scanner->at++;
            end_command(frame, SH_DSEMI);
        } else {
            end_command(frame, SH_SEMI);
        }
        break;
    case '\n':
        end_command(frame, SH_NEWLINE);
        break;
    case '|':
        end_command(frame, SH_PIPE);
        break;
    default:
        end_command(frame, SH_AMP);
    }
    return true;
}

static bool scan_command(struct scanner *scanner)
{
    struct frame *frame = &scanner->frames[scanner->depth];
    const char *text = scanner->text + scanner->at;

    if (text[0] == '\\' && text[1] == '\n') {
        scanner->at += 2;
        return true;
    }
    if (*text == '#' && !frame->in_word) {
        const char *end = strchr(text, '\n');

        if (!end)
            return false;
        scanner->at += (size_t)(end - text);
        return true;
    }
    if ((*text == '<' || *text == '>') && text[1] == '(') {
        begin_word(scanner);
        return enter_construct(scanner, '(', 2);
    }
    if (*text == '`' && frame->kind == '`')
        end_word(scanner);
    if (!strchr(" \t\n;&|<>()", *text)) {
        if (*text != '`' || frame->kind != '`')
            begin_word(scanner);
        return scan_common_syntax(scanner, true);
    }
    end_word(scanner);
    return scan_operator(scanner, frame);
}

static struct place find_place(const char *text)
{
    struct scanner scanner = {.text = text, .frames = {{.place = SH_POSITION_START}}};
    const struct frame *frame;
    bool open_end = true;

    while (open_end && text[scanner.at]) {
        char c = text[scanner.at];

        frame = &scanner.frames[scanner.depth];
        if (holds_commands(frame)) {
            open_end = scan_command(&scanner);
        } else if ((c == '"' && frame->kind == '"') || (c == '}' && frame->kind == '{')) {
            scanner.depth--;
            scanner.at++;
        } else if (frame->kind == 'A' && (c == '(' || c == ')')) {
            struct frame *arithmetic = &scanner.frames[scanner.depth];

            scanner.at++;
            if (c == '(') {
                arithmetic->parens++;
            } else if (arithmetic->parens > 0) {
                arithmetic->parens--;
            } else {
                scanner.depth--;
                scanner.at += text[scanner.at] == ')';
            }
        } else {
            open_end = scan_common_syntax(&scanner, frame->kind == '{'
                && scanner.frames[scanner.depth - 1].kind != '"');
        }
    }
    frame = &scanner.frames[scanner.depth];
    if (open_end) {
        scanner.place.subject = WORD;
        if (frame->kind == '"') {
            scanner.place.quote = '"';
            frame--;
        }
        if (!holds_commands(frame))
            scanner.place.subject = NOTHING;
    }
    if (scanner.place.subject == WORD) {
        scanner.place.begin = frame->in_word ? frame->word : scanner.at;
        scanner.place.command = sh_position_word_role(&frame->place, text + scanner.place.begin,
            strlen(text + scanner.place.begin)) != SH_ROLE_OTHER;
        if (!frame->place.operand)
            scanner.place.before = frame->words;
        if (frame->no_file)
            scanner.place.subject = NOTHING;
    }
    return scanner.place;
}

static const char *variable_value(const char *name, size_t length)
{
    char *copy = strndup(name, length);
    const char *value = NULL;

    if (copy)
        value = sh_var_value(shell, copy, NULL);
    free(copy);
    return value;
}

static bool append_home_directory(struct sh_text *out, const char **word)
{
    size_t length = strcspn(*word + 1, "/");
    const char *home = variable_value("HOME", 4);
    char *user = strndup(*word + 1, length);
    const struct passwd *entry = NULL;
    bool found = user && (*word)[length + 1] == '/';

    if (found && (*user || !home)) {
        if (*user)
            entry = getpwnam(user);
        else
            entry = getpwuid(getuid());
        home = entry ? entry->pw_dir : NULL;
    }
    if (found && home) {
        sh_text_append(out, home, strlen(home));
        *word += length + 1;
    }
    free(user);
    return found && home;
}

static bool append_variable(struct sh_text *out, const char **word)
{
    bool braced = **word == '{';
    const char *name = *word + braced;
    size_t length = variable_name_length(name);
    const char *value;

    if (length == 0 || (braced && name[length] != '}'))
        return false;
    value = variable_value(name, length);
    if (value)
        sh_text_append(out, value, strlen(value));
    *word = name + length + braced;
    return true;
}

static bool append_dollar_quote(struct sh_text *out, const char **word)
{
    char c;

    (*word)++;
    while (sh_dollar_quote_next(word, &c))
        sh_text_append(out, &c, 1);
    if (!**word)
        return false;
    (*word)++;
    return true;
}

static void append_escaped(struct sh_text *out, const char **word, char quote)
{
    char c = '\\';

    if (**word == '\n') {
        (*word)++;
        return;
    }
    if (!quote || strchr("\"\\$`", **word))
        c = *(*word)++;
    sh_text_append(out, &c, 1);
}

static bool unquote_and_expand_word(const char *word, const char *separators, struct sh_text *out,
    size_t *cut, const char **part)
{
    char quote = 0;
    bool start = true;

    *cut = 0;
    if (part)
        *part = word;
    while (*word) {
        char c = *word;
        bool expanded = true;

        if (start && c == '~' && append_home_directory(out, &word)) {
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
            append_escaped(out, &word, quote);
        } else if (c == '`' || ((c == '<' || c == '>') && !quote)) {
            return false;
        } else if (c == '$' && !quote && *word == '\'') {
            expanded = append_dollar_quote(out, &word);
        } else if (c == '$') {
            expanded = append_variable(out, &word);
        } else {
            sh_text_append(out, &c, 1);
            if (!quote && strchr(separators, c)) {
                *cut = out->length;
                if (part)
                    *part = word;
                start = true;
            }
        }
        if (!expanded)
            return false;
    }
    sh_text_append(out, "", 0);
    return !out->failed;
}

enum files {
    ANY_FILE,
    PATH_TO_PROGRAM,
    PROGRAM,
    DIRECTORY
};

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
    const char *path = variable_value("PATH", 4);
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

static void append_quoted(struct sh_text *out, const char *data, size_t length, char quote)
{
    for (size_t i = 0; i < length; i++) {
        char c = data[i];

        if (quote == '\'') {
            if (c == '\'')
                sh_text_append(out, "'\\''", 4);
            else
                sh_text_append(out, &c, 1);
        } else if (quote == '"') {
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

static void insert_character_once(char c)
{
    if (rl_point < rl_end && rl_line_buffer[rl_point] == c) {
        rl_point++;
    } else {
        const char text[] = {c, '\0'};

        rl_insert_text(text);
    }
}

static bool insert_quoted(const char *data, size_t length, char quote)
{
    struct sh_text text = {0};

    append_quoted(&text, data, length, quote);
    if (!text.failed && text.length > 0)
        rl_insert_text(text.data);
    free(text.data);
    return !text.failed;
}

static void quote_typed_exclamation_marks(const char *text, size_t begin)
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
            int behind = left - (int)(i - line);

            rl_point -= behind;
            if (quote) {
                rl_insert_text("\"'");
                rl_point++;
                rl_insert_text("'\"");
            } else {
                rl_insert_text("\\");
                rl_point++;
            }
            rl_point += behind - 1;
        }
    }
}

static void show_candidates(struct sh_candidates *list)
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
    memmove(list->words + 1, list->words, list->count * sizeof *list->words);
    list->words[0] = "";
    list->words[list->count + 1] = NULL;
    rl_filename_completion_desired = 0;
    rl_display_match_list(list->words, (int)list->count, (int)widest);
    memmove(list->words, list->words + 1, list->count * sizeof *list->words);
    rl_point = point;
    rl_forced_update_display();
}

static bool is_readline_variable_on(const char *variable)
{
    const char *value = rl_variable_value(variable);

    return value && strcmp(value, "on") == 0;
}

static char *expanded_word(const char *text, struct word word)
{
    struct sh_text value = {0};
    char *copy;
    size_t cut;

    if (word.length == 0)
        return NULL;
    copy = strndup(text + word.begin, word.length);
    if (!copy || !unquote_and_expand_word(copy, "", &value, &cut, NULL)) {
        free(value.data);
        value.data = NULL;
    }
    free(copy);
    return value.data;
}

static char *command_of_alias(char *command)
{
    for (int i = 0; command && i < 16; i++) {
        const char *value = sh_alias_find(command);
        size_t length;
        char *next;

        if (!value)
            break;
        length = strcspn(value, " \t\n;&|<>()$`\"'\\");
        if (length == 0 || strncmp(command, value, length + 1) == 0)
            break;
        next = strndup(value, length);
        free(command);
        command = next;
    }
    return command;
}

static enum sh_argument_kind add_argument_candidates(struct sh_candidates *list, const char *text,
    const struct words *before, const char *word)
{
    enum sh_argument_kind kind = SH_ARGUMENT_FILE;
    char *command = command_of_alias(expanded_word(text, before->command));
    char *operand = expanded_word(text, before->operand);
    char *previous = expanded_word(text, before->previous);

    if (command && !sh_function_find(command))
        kind = sh_argument_complete(shell, &(struct sh_argument){
            .command = command, .operand = operand, .previous = previous, .word = word,
            .options_ended = before->options_ended}, list);
    free(command);
    free(operand);
    free(previous);
    return kind;
}

static void add_candidates_of_kind(struct sh_candidates *list, enum sh_argument_kind kind,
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

static char *collect_candidates(const char *text, struct place *place, struct sh_candidates *list)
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
    if (assignment_prefix_length(word)) {
        word += assignment_prefix_length(word);
        separators = ":";
    } else if (place->command) {
        kind = SH_ARGUMENT_COMMAND;
    }
    if (!unquote_and_expand_word(word, separators, &value, &cut, &part)) {
        free(value.data);
        return NULL;
    }
    if (kind == SH_ARGUMENT_FILE && !*separators && place->before.command.length > 0)
        kind = add_argument_candidates(list, text, &place->before, value.data);
    add_candidates_of_kind(list, kind, value.data + cut);
    if (list->count == 0 && kind == SH_ARGUMENT_FILE && !*separators) {
        free(value.data);
        value = (struct sh_text){0};
        if (!unquote_and_expand_word(word, "=", &value, &cut, &part)) {
            free(value.data);
            return NULL;
        }
        if (cut > 0)
            add_path(list, value.data + cut, ANY_FILE);
    }
    if (kind != SH_ARGUMENT_LISTED)
        slash = strrchr(value.data + cut, '/');
    if (slash)
        typed = strdup(slash + 1);
    else
        typed = strdup(value.data + cut);
    place->begin = (size_t)(part - text);
    free(value.data);
    return typed;
}

static bool word_continues_after(const char *candidate)
{
    size_t length = strlen(candidate);
    char last;

    if (length == 0)
        return false;
    last = candidate[length - 1];
    return last == '/' || (last == '=' && *candidate == '-');
}

static int complete_word(bool only_show)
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
            typed = collect_candidates(text.data, &place, &list);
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
        size_t common = sh_candidates_common_length(&list);

        rl_begin_undo_group();
        if (place.subject == WORD)
            quote_typed_exclamation_marks(text.data, place.begin);
        if (common > known)
            inserted = insert_quoted(list.words[0] + known, common - known, place.quote);
        if (list.count == 1 && !word_continues_after(list.words[0])) {
            if (place.subject == VARIABLE) {
                if (place.braced)
                    insert_character_once('}');
            } else {
                if (place.quote)
                    insert_character_once(place.quote);
                insert_character_once(' ');
            }
        }
        rl_end_undo_group();
    }
    if (only_show
        || (list.count > 1 && !inserted && is_readline_variable_on("show-all-if-unmodified"))
        || (list.count > 1 && is_readline_variable_on("show-all-if-ambiguous")))
        show_candidates(&list);
    else if (list.count > 1)
        rl_ding();
    free(text.data);
    free(typed);
    sh_candidates_free(&list);
    return 0;
}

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
    return complete_word(true);
}

static int complete_key(int count, int key)
{
    static char *line;
    static int point;
    bool again = rl_last_func == complete_key && line && point == rl_point
        && strcmp(line, rl_line_buffer) == 0;
    int result;

    if (rl_inhibit_completion)
        return insert_key(count, key);
    result = complete_word(again);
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
