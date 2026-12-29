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
/* An fc in a pipeline can select itself, and would never stop. */
#define MAX_FC_DEPTH 16

static struct {
    bool active;
    pid_t owner;
    char *path;   /* Null if nothing is to be saved. */
    int unsaved;  /* Number of entries at the end of the list. */
    bool current; /* The last entry is the command being run. */
    int fc_depth;
} session;

static bool report(const char *subject, const char *reason)
{
    fprintf(stderr, "42sh: %s: %s\n", subject, reason);
    return false;
}

static const char *variable(const struct sh_state *state, const char *name)
{
    const struct sh_var *var = sh_var_find(state, name);

    return var && var->has_value ? var->value : NULL;
}

/* A growing string; add_text keeps it null-terminated. */
struct text {
    char *data;
    size_t length;
    size_t capacity;
};

static bool add_text(struct text *text, const char *data, size_t length)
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

static bool add_string(struct text *text, const char *string)
{
    return add_text(text, string, strlen(string));
}

/*
 * The file
 *
 * Bash's format with times: a line "#seconds" and then the command, which may
 * have several lines. A command line that looks like a time, or like an escaped
 * one, gets a backslash in front. Lines before the first time are commands of
 * one line each, so files without times can be read as well.
 */

static bool is_time(const char *line)
{
    return line[0] == '#' && isdigit((unsigned char)line[1]);
}

static bool is_escaped_time(const char *line)
{
    return *line == '\\' && is_time(line + strspn(line, "\\"));
}

static bool is_blank(const char *text)
{
    return text[strspn(text, " \t\n")] == '\0';
}

static void load_entry(struct text *entry, const char *time)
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
        if (is_time(line)) {
            load_entry(&entry, time);
            free(time);
            line[strcspn(line, "\n")] = '\0';
            time = strdup(line);
            ok = time != NULL;
            continue;
        }
        ok = add_string(&entry, line + (time && is_escaped_time(line)));
        if (ok && !time)
            load_entry(&entry, NULL);
    }
    if (ok)
        load_entry(&entry, time);
    ok = ok && !ferror(file);
    free(entry.data);
    free(time);
    free(line);
    return ok;
}

/* Opening must not block, as a FIFO would. */
static int open_regular(const char *path, int flags)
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
    int fd = open_regular(path, O_RDONLY);
    FILE *file;
    bool ok;

    if (fd < 0)
        return errno == ENOENT || report(path, strerror(errno));
    file = fdopen(fd, "r");
    if (!file) {
        report(path, strerror(errno));
        close(fd);
        return false;
    }
    ok = load_lines(file);
    fclose(file);
    return ok || report(path, "cannot read history");
}

static bool encode_entry(struct text *text, const HIST_ENTRY *entry)
{
    const char *line = entry->line;
    char now[32];

    snprintf(now, sizeof now, "#%lld", (long long)time(NULL));
    if (!add_string(text, entry->timestamp && is_time(entry->timestamp)
            ? entry->timestamp : now) || !add_text(text, "\n", 1))
        return false;
    for (;;) {
        size_t length = strcspn(line, "\n");

        if (((is_time(line) || is_escaped_time(line)) && !add_text(text, "\\", 1))
            || !add_text(text, line, length) || !add_text(text, "\n", 1))
            return false;
        if (!line[length])
            return true;
        line += length + 1;
    }
}

/* Wait for a moment, but do not hang on a stopped process. */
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

/* Append all of data or nothing, on a line of its own. */
static bool append_locked(int fd, const struct text *text)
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
        report(session.path, strerror(errno));
    errno = error;
    return false;
}

bool sh_history_persist(void)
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
        return report(session.path, strerror(ENOMEM));
    }
    fd = open_regular(session.path, O_RDWR | O_CREAT | O_APPEND);
    ok = fd >= 0 && lock_file(fd) && append_locked(fd, &text);
    if (!ok)
        report(session.path, strerror(errno));
    if (fd >= 0)
        close(fd); /* This also unlocks it. */
    free(text.data);
    if (ok)
        session.unsaved = 0;
    return ok;
}

/* The session */

static char *history_path(const struct sh_state *state)
{
    const char *path = variable(state, "HISTFILE");
    const char *home = variable(state, "HOME");
    struct text text = {0};

    if (path)
        return *path ? strdup(path) : NULL;
    if (!home || !*home)
        return NULL;
    if (add_string(&text, home) && add_string(&text, DEFAULT_FILE))
        return text.data;
    free(text.data);
    return NULL;
}

static int history_size(const struct sh_state *state)
{
    const char *text = variable(state, "HISTSIZE");
    char *end;
    long size;

    if (!text || !isdigit((unsigned char)*text))
        return DEFAULT_SIZE;
    size = strtol(text, &end, 10); /* LONG_MAX if out of range. */
    if (*end)
        return DEFAULT_SIZE;
    return size > INT_MAX ? INT_MAX : (int)size;
}

/* A ! that belongs to the shell: $!, ${!, !( and a pattern like [!a]. */
static int inhibit_expansion(char *line, int index)
{
    if (index > 0 && line[index - 1] == '$')
        return 1;
    if (index > 1 && line[index - 1] == '{' && line[index - 2] == '$')
        return 1;
    if (index > 0 && line[index - 1] == '[' && strchr(line + index + 1, ']'))
        return 1;
    return line[index + 1] == '(';
}

/* A character device such as /dev/null is not a history file: nothing is
   loaded from it and nothing is saved to it. */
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
    history_inhibit_expansion_function = inhibit_expansion;
    stifle_history(history_size(state));
    session.active = true;
    session.owner = getpid();
    session.path = history_path(state);
    if (session.path && is_character_device(session.path)) {
        free(session.path);
        session.path = NULL;
    }
    if (session.path && !load_file(session.path)) {
        /* It may be something else, so leave it alone. */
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

int sh_history_next(void)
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
        report("history", strerror(ENOMEM));
        return;
    }
    add_history(copy);
    free(copy);
    using_history();
    session.current = history_length > 0;
    if (session.unsaved < history_length)
        session.unsaved++;
}

static void remove_current(void)
{
    if (!session.current || history_length == 0)
        return;
    free_history_entry(remove_history(history_length - 1));
    using_history();
    if (session.unsaved > 0)
        session.unsaved--;
    session.current = false;
}

/* Expansion */

/* The quote left open at the end of text, or "". */
static const char *open_quote(const char *text)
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
        } else if (*text == '\'' || *text == '"') {
            quote = *text == '"' ? "\"" : "'";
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
    const char *quote = before ? open_quote(before) : "";
    size_t length = strlen(line);
    bool newline = length > 0 && line[length - 1] == '\n';
    struct text input = {0};
    struct text output = {0};
    char *result = NULL;
    int code = 0;
    bool ok;

    *expanded = NULL;
    /* History takes one line, so repeat the quote that is still open. */
    ok = add_string(&input, quote)
        && add_text(&input, line, length - newline);
    if (ok) {
        using_history();
        code = history_expand(input.data, &result);
    }
    free(input.data);
    if (ok && code < 0) {
        report("history", result ? result : "expansion failed");
        free(result);
        return SH_HISTORY_ERROR;
    }
    ok = ok && result && add_string(&output, result + (strncmp(result, quote, strlen(quote)) == 0 ? strlen(quote) : 0))
        && (!newline || add_text(&output, "\n", 1));
    free(result);
    if (!ok) {
        free(output.data);
        report("history", strerror(ENOMEM));
        return SH_HISTORY_ERROR;
    }
    *expanded = output.data;
    if (code == 2)
        return SH_HISTORY_PRINT_ONLY;
    return code == 1 ? SH_HISTORY_EXPANDED : SH_HISTORY_UNCHANGED;
}

/* fc */

struct fc_options {
    const char *editor;
    bool list;
    bool plain;
    bool reverse;
    bool again;
};

static int fc_error(const char *reason)
{
    report("fc", reason);
    return 1;
}

static int fc_usage(void)
{
    fputs("usage: fc [-r] [-e editor] [first [last]]\n"
        "       fc -l [-nr] [first [last]]\n"
        "       fc -s [old=new] [first]\n", stderr);
    return 2;
}

/* Moves *operands past the options. A negative number is an operand. */
static bool fc_parse(char *const **operands, struct fc_options *options)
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
                options->editor = option[1] ? option + 1 : *++argv;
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
    return options->list ? !options->editor : !options->plain;
}

/*
 * Find the list index an operand stands for, among the first count entries. A
 * number can give an index outside of them.
 */
static bool fc_find(const char *operand, int count, long *index)
{
    bool sign = *operand == '-' || *operand == '+';
    char *end;

    if (isdigit((unsigned char)operand[sign])) {
        long number = strtol(operand, &end, 10); /* Saturates. */

        if (!*end) {
            *index = *operand == '-' ? count + number : number - history_base;
            return true;
        }
    }
    for (*index = count - 1; *index >= 0; --*index) {
        if (strncmp(history_list()[*index]->line, operand, strlen(operand)) == 0)
            return true;
    }
    return report(operand, "no such command in history");
}

static long clamp(long index, int count)
{
    if (index < 0)
        return 0;
    return index < count ? index : count - 1;
}

static bool fc_single(const char *operand, int count, long *index)
{
    if (!operand)
        *index = count - 1;
    else if (!fc_find(operand, count, index))
        return false;
    if (*index < 0 || *index >= count)
        return report(operand ? operand : "fc", "no such command in history");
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
            bool ok = add_text(&text, "\t", 1) && add_text(&text, line, length)
                && add_text(&text, "\n", 1)
                && write_all(STDOUT_FILENO, text.data, text.length);

            free(text.data);
            if (!ok)
                return fc_error(strerror(errno));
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
        return fc_error("nested too deeply");
    session.fc_depth++;
    status = run(state, source);
    session.fc_depth--;
    return status;
}

/* Run commands in place of the fc command, in the history as well. */
static int fc_replay(struct sh_state *state, const char *source,
    sh_history_runner *run)
{
    size_t length = strlen(source);

    remove_current();
    if (is_blank(source))
        return 0;
    fprintf(stderr, "%s%s", source, source[length - 1] == '\n' ? "" : "\n");
    sh_history_add(source);
    return fc_execute(state, source, run);
}

static int fc_again(struct sh_state *state, char *const operands[], int count,
    sh_history_runner *run)
{
    const char *equals = operands[0] ? strchr(operands[0], '=') : NULL;
    const char *old = equals ? operands[0] : NULL;
    const char *line;
    const char *found = NULL;
    struct text text = {0};
    long index;
    int status;
    bool ok;

    operands += old != NULL;
    if (operands[0] && operands[1])
        return fc_usage();
    if (old && equals == old)
        return fc_error("empty text to replace");
    if (!fc_single(operands[0], count, &index))
        return 1;
    line = history_list()[index]->line;
    if (old) {
        size_t length = (size_t)(equals - old);

        for (found = line; *found && strncmp(found, old, length) != 0;)
            found++;
        if (!*found)
            found = NULL;
        else
            ok = add_text(&text, line, (size_t)(found - line))
                && add_string(&text, equals + 1)
                && add_string(&text, found + length);
    }
    if (!found)
        ok = add_string(&text, line);
    status = ok ? fc_replay(state, text.data, run) : fc_error(strerror(ENOMEM));
    free(text.data);
    return status;
}

/* Create a file with the commands. Returns its path, which the caller frees. */
static char *fc_write(const struct sh_state *state, long first, long last)
{
    const char *directory = variable(state, "TMPDIR");
    long step = first <= last ? 1 : -1;
    struct text path = {0};
    struct text text = {0};
    int fd = -1;
    bool ok = add_string(&path, directory && *directory ? directory : "/tmp")
        && add_string(&path, "/42sh-fc-XXXXXX");

    for (long i = first; ok; i += step) {
        ok = add_string(&text, history_list()[i]->line)
            && add_text(&text, "\n", 1);
        if (i == last)
            break;
    }
    if (!ok)
        errno = ENOMEM;
    else
        fd = mkstemp(path.data);
    ok = fd >= 0 && write_all(fd, text.data, text.length);
    if (!ok)
        fc_error(strerror(errno));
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

static bool fc_read(const char *path, struct text *text)
{
    char buffer[4096];
    ssize_t length = -1;
    int fd = open_regular(path, O_RDONLY); /* Editors may replace the file. */

    if (fd >= 0) {
        while ((length = read(fd, buffer, sizeof buffer)) > 0) {
            if (memchr(buffer, '\0', (size_t)length)) {
                errno = EINVAL;
                length = -1;
                break;
            }
            if (!add_text(text, buffer, (size_t)length)) {
                errno = ENOMEM;
                length = -1;
                break;
            }
        }
    }
    if (length == 0 && !add_text(text, "", 0)) {
        errno = ENOMEM;
        length = -1;
    }
    if (length < 0)
        fc_error(strerror(errno));
    if (fd >= 0)
        close(fd);
    return length == 0;
}

/* editor is shell text, such as "vi -e"; path becomes one quoted word. */
static bool editor_command(struct text *text, const char *editor,
    const char *path)
{
    if (!add_string(text, editor) || !add_string(text, " '"))
        return false;
    for (; *path; path++) {
        if (!(*path == '\'' ? add_string(text, "'\\''") : add_text(text, path, 1)))
            return false;
    }
    return add_text(text, "'", 1);
}

static int fc_edit(struct sh_state *state, const char *editor, long first,
    long last, sh_history_runner *run)
{
    char *path = fc_write(state, first, last);
    struct text command = {0};
    struct text text = {0};
    int status;

    if (!path)
        return 1;
    if (!editor)
        editor = variable(state, "FCEDIT");
    if (!editor || !*editor)
        editor = "ed";
    if (editor_command(&command, editor, path))
        status = fc_execute(state, command.data, run);
    else
        status = fc_error(strerror(ENOMEM));
    if (status == 0 && !state->exit_requested)
        status = fc_read(path, &text) ? 0 : 1;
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

    if (!fc_parse(&operands, &options))
        return fc_usage();
    if (options.again)
        return fc_again(state, operands, count, run);
    if (operands[0] && operands[1] && operands[2])
        return fc_usage();
    if (count == 0)
        return options.list ? 0 : fc_error("history is empty");
    if (operands[0] && (options.list || operands[1])) {
        /* Ranges are cut to what there is. */
        last = count - 1;
        if (!fc_find(operands[0], count, &first)
            || (operands[1] && !fc_find(operands[1], count, &last)))
            return 1;
        first = clamp(first, count);
        last = clamp(last, count);
    } else if (options.list) {
        last = count - 1;
        first = clamp(count - LIST_LENGTH, count);
    } else {
        if (!fc_single(operands[0], count, &first))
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
    return fc_edit(state, options.editor, first, last, run);
}
