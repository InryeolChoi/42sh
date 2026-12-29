#include "sh_history.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <readline/history.h>

#define DEFAULT_FILE "/.42sh_history"
#define DEFAULT_SIZE 500
#define LIST_LENGTH 16
#define LOCK_ATTEMPTS 100
#define MAX_FC_DEPTH 16

static struct {
    bool active;
    pid_t owner;
    char *path;
    int unsaved;
    bool current;
    int fc_depth;
} session;

static bool report_error(const char *subject, const char *reason)
{
    fprintf(stderr, "42sh: %s: %s\n", subject, reason);
    return false;
}

struct text {
    char *data;
    size_t length;
    size_t capacity;
};

static bool append_text(struct text *text, const char *data, size_t length)
{
    if (length >= SIZE_MAX / 2 - text->length)
        return false;
    if (text->length + length >= text->capacity) {
        size_t capacity = (text->length + length + 1) * 2;
        char *memory = capacity > length ? realloc(text->data, capacity) : NULL;

        if (!memory)
            return false;
        text->data = memory;
        text->capacity = capacity;
    }
    memcpy(text->data + text->length, data, length);
    text->length += length;
    text->data[text->length] = '\0';
    return true;
}

static bool append_string(struct text *text, const char *string)
{
    return append_text(text, string, strlen(string));
}

static bool is_timestamp(const char *line)
{
    return line[0] == '#' && isdigit((unsigned char)line[1]);
}

static bool is_escaped_timestamp(const char *line)
{
    return *line == '\\' && is_timestamp(line + strspn(line, "\\"));
}

static bool is_blank(const char *text)
{
    return text[strspn(text, " \t\n")] == '\0';
}

static void add_loaded_entry(struct text *entry, const char *time)
{
    if (entry->length > 0 && entry->data[entry->length - 1] == '\n')
        entry->data[--entry->length] = '\0';
    if (entry->length > 0 && !is_blank(entry->data)) {
        add_history(entry->data);
        if (time)
            add_history_time(time);
    }
    entry->length = 0;
}

static bool load_lines(FILE *file)
{
    struct text entry = {0};
    char *time = NULL;
    char *line = NULL;
    size_t capacity = 0;
    bool ok = true;

    while (ok && getline(&line, &capacity, file) >= 0) {
        if (is_timestamp(line)) {
            add_loaded_entry(&entry, time);
            free(time);
            line[strcspn(line, "\n")] = '\0';
            time = strdup(line);
            ok = time != NULL;
            continue;
        }
        ok = append_string(&entry, line + (time && is_escaped_timestamp(line)));
        if (ok && !time)
            add_loaded_entry(&entry, NULL);
    }
    if (ok)
        add_loaded_entry(&entry, time);
    ok = ok && !ferror(file);
    free(entry.data);
    free(time);
    free(line);
    return ok;
}

static int open_regular_file(const char *path, int flags)
{
    struct stat status;
    int fd = open(path, flags | O_CLOEXEC | O_NONBLOCK, 0600);

    if (fd >= 0 && (fstat(fd, &status) < 0 || !S_ISREG(status.st_mode))) {
        close(fd);
        errno = EINVAL;
        return -1;
    }
    return fd;
}

static bool load_file(const char *path)
{
    int fd = open_regular_file(path, O_RDONLY);
    FILE *file;
    bool ok;

    if (fd < 0)
        return errno == ENOENT || report_error(path, strerror(errno));
    file = fdopen(fd, "r");
    if (!file) {
        report_error(path, strerror(errno));
        close(fd);
        return false;
    }
    ok = load_lines(file);
    fclose(file);
    return ok || report_error(path, "cannot read history");
}

static bool encode_entry(struct text *text, const HIST_ENTRY *entry)
{
    const char *line = entry->line;
    const char *timestamp = entry->timestamp;
    char now[32];

    if (!timestamp || !is_timestamp(timestamp)) {
        snprintf(now, sizeof now, "#%lld", (long long)time(NULL));
        timestamp = now;
    }
    if (!append_string(text, timestamp) || !append_text(text, "\n", 1))
        return false;
    for (;;) {
        size_t length = strcspn(line, "\n");

        if (((is_timestamp(line) || is_escaped_timestamp(line)) && !append_text(text, "\\", 1))
            || !append_text(text, line, length) || !append_text(text, "\n", 1))
            return false;
        if (!line[length])
            return true;
        line += length + 1;
    }
}

static bool lock_file(int fd)
{
    struct flock lock = {.l_type = F_WRLCK, .l_whence = SEEK_SET};
    struct timespec pause = {.tv_nsec = 10000000};

    for (int i = 0; i < LOCK_ATTEMPTS; i++) {
        if (fcntl(fd, F_SETLK, &lock) == 0)
            return true;
        if (errno != EACCES && errno != EAGAIN && errno != EINTR)
            return false;
        nanosleep(&pause, NULL);
    }
    return false;
}

static bool write_all(int fd, const char *data, size_t length)
{
    while (length > 0) {
        ssize_t written = write(fd, data, length);

        if (written < 0 && errno != EINTR)
            return false;
        if (written > 0) {
            data += written;
            length -= (size_t)written;
        }
    }
    return true;
}

static bool append_to_locked_file(int fd, const struct text *text)
{
    off_t end = lseek(fd, 0, SEEK_END);
    char last = '\n';
    int error;

    if (end < 0 || (end > 0 && pread(fd, &last, 1, end - 1) != 1))
        return false;
    if ((last == '\n' || write_all(fd, "\n", 1))
        && write_all(fd, text->data, text->length))
        return true;
    error = errno;
    if (ftruncate(fd, end) < 0)
        report_error(session.path, strerror(errno));
    errno = error;
    return false;
}

bool sh_history_save(void)
{
    struct text text = {0};
    HIST_ENTRY **entries = history_list();
    bool ok = true;
    int fd;

    if (!session.active || !session.path || session.owner != getpid()
        || session.unsaved == 0 || !entries)
        return true;
    for (int i = history_length - session.unsaved; ok && i < history_length; i++)
        ok = encode_entry(&text, entries[i]);
    if (!ok) {
        free(text.data);
        return report_error(session.path, strerror(ENOMEM));
    }
    fd = open_regular_file(session.path, O_RDWR | O_CREAT | O_APPEND);
    ok = fd >= 0 && lock_file(fd) && append_to_locked_file(fd, &text);
    if (!ok)
        report_error(session.path, strerror(errno));
    if (fd >= 0)
        close(fd);
    free(text.data);
    if (ok)
        session.unsaved = 0;
    return ok;
}

static char *history_path(const struct sh_state *state)
{
    const char *path = sh_var_value(state, "HISTFILE", NULL);
    const char *home = sh_var_value(state, "HOME", NULL);
    struct text text = {0};

    if (path)
        return *path ? strdup(path) : NULL;
    if (!home || !*home)
        return NULL;
    if (append_string(&text, home) && append_string(&text, DEFAULT_FILE))
        return text.data;
    free(text.data);
    return NULL;
}

static int history_size(const struct sh_state *state)
{
    const char *text = sh_var_value(state, "HISTSIZE", NULL);
    char *end;
    long size;

    if (!text || !isdigit((unsigned char)*text))
        return DEFAULT_SIZE;
    size = strtol(text, &end, 10);
    if (*end)
        return DEFAULT_SIZE;
    if (size > INT_MAX)
        return INT_MAX;
    return (int)size;
}

static int is_shell_exclamation_mark(char *line, int index)
{
    if (index > 0 && line[index - 1] == '$')
        return 1;
    if (index > 1 && line[index - 1] == '{' && line[index - 2] == '$')
        return 1;
    if (index > 0 && line[index - 1] == '[' && strchr(line + index + 1, ']'))
        return 1;
    return line[index + 1] == '(';
}

static bool is_character_device(const char *path)
{
    struct stat status;

    return stat(path, &status) == 0 && S_ISCHR(status.st_mode);
}

bool sh_history_init(const struct sh_state *state)
{
    sh_history_destroy();
    using_history();
    history_comment_char = '#';
    history_quotes_inhibit_expansion = 1;
    history_search_delimiter_chars = ";&()|<>";
    history_inhibit_expansion_function = is_shell_exclamation_mark;
    stifle_history(history_size(state));
    session.active = true;
    session.owner = getpid();
    session.path = history_path(state);
    if (session.path && is_character_device(session.path)) {
        free(session.path);
        session.path = NULL;
    }
    if (session.path && !load_file(session.path)) {
        free(session.path);
        session.path = NULL;
        return false;
    }
    using_history();
    return true;
}

void sh_history_destroy(void)
{
    clear_history();
    history_base = 1;
    free(session.path);
    memset(&session, 0, sizeof session);
}

int sh_history_next_number(void)
{
    return history_base + history_length;
}

void sh_history_add(const char *command)
{
    size_t length = strlen(command);
    char *copy;

    session.current = false;
    if (!session.active || is_blank(command))
        return;
    while (command[length - 1] == '\n')
        length--;
    copy = strndup(command, length);
    if (!copy) {
        report_error("history", strerror(ENOMEM));
        return;
    }
    add_history(copy);
    free(copy);
    using_history();
    session.current = history_length > 0;
    if (session.unsaved < history_length)
        session.unsaved++;
}

static void remove_current_entry(void)
{
    if (!session.current || history_length == 0)
        return;
    free_history_entry(remove_history(history_length - 1));
    using_history();
    if (session.unsaved > 0)
        session.unsaved--;
    session.current = false;
}

static const char *find_open_quote(const char *text)
{
    const char *quote = "";
    bool word_start = true;

    for (; *text; text++) {
        bool blank = strchr(" \t\n;&|()<>", *text) != NULL;

        if (*text == '\\' && *quote != '\'') {
            if (!*++text)
                break;
        } else if (*quote) {
            if (*text == quote[strlen(quote) - 1])
                quote = "";
        } else if (*text == '$' && text[1] == '\'') {
            quote = "$'";
            text++;
        } else if (*text == '\'') {
            quote = "'";
        } else if (*text == '"') {
            quote = "\"";
        } else if (*text == '#' && word_start) {
            text += strcspn(text, "\n");
            if (!*text)
                break;
            blank = true;
        }
        word_start = blank && !*quote;
    }
    return quote;
}

enum sh_history_result sh_history_expand(const char *before, const char *line,
    char **expanded)
{
    const char *quote = "";
    size_t length = strlen(line);
    bool newline = length > 0 && line[length - 1] == '\n';
    struct text input = {0};
    struct text output = {0};
    char *result = NULL;
    const char *without_quote;
    int code = 0;
    bool ok;

    *expanded = NULL;
    if (before)
        quote = find_open_quote(before);
    ok = append_string(&input, quote)
        && append_text(&input, line, length - newline);
    if (ok) {
        using_history();
        code = history_expand(input.data, &result);
    }
    free(input.data);
    if (ok && code < 0) {
        report_error("history", result ? result : "expansion failed");
        free(result);
        return SH_HISTORY_ERROR;
    }
    without_quote = result;
    if (result && strncmp(result, quote, strlen(quote)) == 0)
        without_quote += strlen(quote);
    ok = ok && result && append_string(&output, without_quote)
        && (!newline || append_text(&output, "\n", 1));
    free(result);
    if (!ok) {
        free(output.data);
        report_error("history", strerror(ENOMEM));
        return SH_HISTORY_ERROR;
    }
    *expanded = output.data;
    if (code == 2)
        return SH_HISTORY_PRINT_ONLY;
    if (code == 1)
        return SH_HISTORY_EXPANDED;
    return SH_HISTORY_UNCHANGED;
}

struct fc_options {
    const char *editor;
    bool list;
    bool plain;
    bool reverse;
    bool again;
};

static int fc_print_error(const char *reason)
{
    report_error("fc", reason);
    return 1;
}

static int fc_print_usage(void)
{
    fputs("usage: fc [-r] [-e editor] [first [last]]\n"
        "       fc -l [-nr] [first [last]]\n"
        "       fc -s [old=new] [first]\n", stderr);
    return 2;
}

static bool fc_parse_options(char *const **operands, struct fc_options *options)
{
    char *const *argv = *operands;

    for (; *argv && argv[0][0] == '-' && argv[0][1]
        && !isdigit((unsigned char)argv[0][1]); argv++) {
        const char *option = *argv + 1;

        if (strcmp(option, "-") == 0) {
            argv++;
            break;
        }
        for (; *option; option++) {
            if (*option == 'e') {
                options->editor = option + 1;
                if (!option[1])
                    options->editor = *++argv;
                if (!options->editor)
                    return false;
                break;
            }
            if (!strchr("lnrs", *option))
                return false;
            options->list |= *option == 'l';
            options->plain |= *option == 'n';
            options->reverse |= *option == 'r';
            options->again |= *option == 's';
        }
    }
    *operands = argv;
    if (options->again)
        return !options->list && !options->plain && !options->reverse
            && !options->editor;
    if (options->list)
        return !options->editor;
    return !options->plain;
}

static bool fc_find_entry(const char *operand, int count, long *index)
{
    bool sign = *operand == '-' || *operand == '+';
    char *end;

    if (isdigit((unsigned char)operand[sign])) {
        long number = strtol(operand, &end, 10);

        if (!*end && *operand == '-') {
            *index = count + number;
            return true;
        }
        if (!*end) {
            *index = number - history_base;
            return true;
        }
    }
    for (*index = count - 1; *index >= 0; --*index) {
        if (strncmp(history_list()[*index]->line, operand, strlen(operand)) == 0)
            return true;
    }
    return report_error(operand, "no such command in history");
}

static long limit_index(long index, int count)
{
    if (index < 0)
        return 0;
    if (index >= count)
        return count - 1;
    return index;
}

static bool fc_find_single_entry(const char *operand, int count, long *index)
{
    if (!operand)
        *index = count - 1;
    else if (!fc_find_entry(operand, count, index))
        return false;
    if (*index < 0 || *index >= count)
        return report_error(operand ? operand : "fc", "no such command in history");
    return true;
}

static int fc_list(long first, long last, bool numbers)
{
    long step = first <= last ? 1 : -1;

    for (long i = first;; i += step) {
        const char *line = history_list()[i]->line;

        if (numbers && dprintf(STDOUT_FILENO, "%ld", history_base + i) < 0)
            return 1;
        for (;;) {
            size_t length = strcspn(line, "\n");
            struct text text = {0};
            bool ok = append_text(&text, "\t", 1) && append_text(&text, line, length)
                && append_text(&text, "\n", 1)
                && write_all(STDOUT_FILENO, text.data, text.length);

            free(text.data);
            if (!ok)
                return fc_print_error(strerror(errno));
            if (!line[length])
                break;
            line += length + 1;
        }
        if (i == last)
            return 0;
    }
}

static int fc_execute(struct sh_state *state, const char *source,
    sh_history_runner *run)
{
    int status;

    if (session.fc_depth >= MAX_FC_DEPTH)
        return fc_print_error("nested too deeply");
    session.fc_depth++;
    status = run(state, source);
    session.fc_depth--;
    return status;
}

static int fc_replay(struct sh_state *state, const char *source,
    sh_history_runner *run)
{
    size_t length = strlen(source);

    remove_current_entry();
    if (is_blank(source))
        return 0;
    fputs(source, stderr);
    if (source[length - 1] != '\n')
        fputc('\n', stderr);
    sh_history_add(source);
    return fc_execute(state, source, run);
}

static int fc_run_again(struct sh_state *state, char *const operands[], int count,
    sh_history_runner *run)
{
    const char *equals = NULL;
    const char *old = NULL;
    const char *line;
    const char *found = NULL;
    struct text text = {0};
    long index;
    int status;
    bool ok;

    if (operands[0])
        equals = strchr(operands[0], '=');
    if (equals)
        old = *operands++;
    if (operands[0] && operands[1])
        return fc_print_usage();
    if (old && equals == old)
        return fc_print_error("empty text to replace");
    if (!fc_find_single_entry(operands[0], count, &index))
        return 1;
    line = history_list()[index]->line;
    if (old) {
        size_t length = (size_t)(equals - old);

        for (found = line; *found && strncmp(found, old, length) != 0;)
            found++;
        if (!*found)
            found = NULL;
        else
            ok = append_text(&text, line, (size_t)(found - line))
                && append_string(&text, equals + 1)
                && append_string(&text, found + length);
    }
    if (!found)
        ok = append_string(&text, line);
    status = ok ? fc_replay(state, text.data, run) : fc_print_error(strerror(ENOMEM));
    free(text.data);
    return status;
}

static char *fc_write_commands_to_file(const struct sh_state *state, long first, long last)
{
    const char *directory = sh_var_value(state, "TMPDIR", NULL);
    long step = first <= last ? 1 : -1;
    struct text path = {0};
    struct text text = {0};
    int fd = -1;
    bool ok;

    if (!directory || !*directory)
        directory = "/tmp";
    ok = append_string(&path, directory) && append_string(&path, "/42sh-fc-XXXXXX");
    for (long i = first; ok; i += step) {
        ok = append_string(&text, history_list()[i]->line)
            && append_text(&text, "\n", 1);
        if (i == last)
            break;
    }
    if (!ok)
        errno = ENOMEM;
    else
        fd = mkstemp(path.data);
    ok = fd >= 0 && write_all(fd, text.data, text.length);
    if (!ok)
        fc_print_error(strerror(errno));
    if (fd >= 0) {
        close(fd);
        if (!ok)
            unlink(path.data);
    }
    free(text.data);
    if (ok)
        return path.data;
    free(path.data);
    return NULL;
}

static bool fc_read_commands_from_file(const char *path, struct text *text)
{
    char buffer[4096];
    ssize_t length = -1;
    int fd = open_regular_file(path, O_RDONLY);

    if (fd >= 0) {
        while ((length = read(fd, buffer, sizeof buffer)) > 0) {
            if (memchr(buffer, '\0', (size_t)length)) {
                errno = EINVAL;
                length = -1;
                break;
            }
            if (!append_text(text, buffer, (size_t)length)) {
                errno = ENOMEM;
                length = -1;
                break;
            }
        }
    }
    if (length == 0 && !append_text(text, "", 0)) {
        errno = ENOMEM;
        length = -1;
    }
    if (length < 0)
        fc_print_error(strerror(errno));
    if (fd >= 0)
        close(fd);
    return length == 0;
}

static bool make_editor_command(struct text *text, const char *editor,
    const char *path)
{
    if (!append_string(text, editor) || !append_string(text, " '"))
        return false;
    for (; *path; path++) {
        bool ok;

        if (*path == '\'')
            ok = append_string(text, "'\\''");
        else
            ok = append_text(text, path, 1);
        if (!ok)
            return false;
    }
    return append_text(text, "'", 1);
}

static int fc_edit_and_run(struct sh_state *state, const char *editor, long first,
    long last, sh_history_runner *run)
{
    char *path = fc_write_commands_to_file(state, first, last);
    struct text command = {0};
    struct text text = {0};
    int status;

    if (!path)
        return 1;
    if (!editor)
        editor = sh_var_value(state, "FCEDIT", NULL);
    if (!editor || !*editor)
        editor = "ed";
    if (make_editor_command(&command, editor, path))
        status = fc_execute(state, command.data, run);
    else
        status = fc_print_error(strerror(ENOMEM));
    if (status == 0 && !state->exit_requested)
        status = !fc_read_commands_from_file(path, &text);
    unlink(path);
    if (status == 0 && !state->exit_requested)
        status = fc_replay(state, text.data, run);
    free(path);
    free(command.data);
    free(text.data);
    return status;
}

int sh_history_fc(struct sh_state *state, char *const argv[],
    sh_history_runner *run)
{
    struct fc_options options = {0};
    char *const *operands = argv + 1;
    int count = history_length - session.current;
    long first;
    long last;

    if (!fc_parse_options(&operands, &options))
        return fc_print_usage();
    if (options.again)
        return fc_run_again(state, operands, count, run);
    if (operands[0] && operands[1] && operands[2])
        return fc_print_usage();
    if (count == 0 && options.list)
        return 0;
    if (count == 0)
        return fc_print_error("history is empty");
    if (operands[0] && (options.list || operands[1])) {
        last = count - 1;
        if (!fc_find_entry(operands[0], count, &first)
            || (operands[1] && !fc_find_entry(operands[1], count, &last)))
            return 1;
        first = limit_index(first, count);
        last = limit_index(last, count);
    } else if (options.list) {
        last = count - 1;
        first = limit_index(count - LIST_LENGTH, count);
    } else {
        if (!fc_find_single_entry(operands[0], count, &first))
            return 1;
        last = first;
    }
    if (options.reverse) {
        long swap = first;

        first = last;
        last = swap;
    }
    if (options.list)
        return fc_list(first, last, !options.plain);
    return fc_edit_and_run(state, options.editor, first, last, run);
}
