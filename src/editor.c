#include "editor.h"
#include "jobs.h"
#include "sh_history.h"

#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <termios.h>
#include <unistd.h>

#include <readline/readline.h>

static volatile sig_atomic_t interrupted;
static volatile sig_atomic_t child_changed;
static char *ready_line;
static bool continuing;
static bool ready;
static bool terminal_is_gone;

void sh_editor_interrupt(int signum)
{
    (void)signum;
    interrupted = 1;
}

bool sh_editor_take_interrupt(void)
{
    if (!interrupted)
        return false;
    interrupted = 0;
    return true;
}

static char *replacement;

static int edit_line_in_external_editor(int count, int key)
{
    static const char fc[] = "\\fc -e \"${VISUAL:-${EDITOR:-vi}}\"";
    char number[sizeof fc + 24];

    if (continuing)
        return rl_ding();
    if (rl_explicit_arg) {
        snprintf(number, sizeof number, "%s %d", fc, count);
        replacement = strdup(number);
    } else {
        sh_history_add(rl_line_buffer);
        replacement = strdup(fc);
    }
    if (!replacement)
        return rl_ding();
    return rl_newline(1, key);
}

void sh_editor_init(void)
{
    rl_readline_name = "42sh";
    rl_outstream = stderr;
    rl_initialize();
    rl_add_defun("edit-and-execute-command", edit_line_in_external_editor, -1);
    rl_bind_key_if_unbound_in_map('v', edit_line_in_external_editor, vi_movement_keymap);
    rl_bind_keyseq_if_unbound_in_map("\\C-x\\C-e", edit_line_in_external_editor,
        emacs_standard_keymap);
}

bool sh_editor_is_vi(void)
{
    return rl_editing_mode == 0;
}

void sh_editor_set_vi(bool vi)
{
    if (vi != sh_editor_is_vi())
        rl_variable_bind("editing-mode", vi ? "vi" : "emacs");
}

static void receive_finished_line(char *line)
{
    if (replacement) {
        free(line);
        line = replacement;
        replacement = NULL;
    }
    ready_line = line;
    ready = true;
    if (!interrupted)
        rl_callback_handler_remove();
}

static char *pasted;
static char *next_line;

void sh_editor_discard(void)
{
    free(pasted);
    pasted = NULL;
    next_line = NULL;
}

static ssize_t copy_line_to_buffer(char **line, size_t *capacity, const char *text)
{
    size_t length = strlen(text);
    char *memory;

    if (length > (size_t)SSIZE_MAX - 1 || length >= SIZE_MAX - 1) {
        errno = EOVERFLOW;
        return -1;
    }
    if (*capacity < length + 2) {
        memory = realloc(*line, length + 2);
        if (!memory)
            return -1;
        *line = memory;
        *capacity = length + 2;
    }
    memcpy(*line, text, length);
    (*line)[length++] = '\n';
    (*line)[length] = '\0';
    return (ssize_t)length;
}

static ssize_t take_pasted_line(char **line, size_t *capacity)
{
    char *text = next_line;
    char *end = strchr(text, '\n');
    ssize_t result;

    next_line = end ? end + 1 : NULL;
    if (end)
        *end = '\0';
    result = copy_line_to_buffer(line, capacity, text);
    if (!next_line || result < 0)
        sh_editor_discard();
    return result;
}

static void note_child_change(int signum)
{
    (void)signum;
    child_changed = 1;
}

struct child_watch {
    struct sigaction action;
    sigset_t mask;
};

static void watch_children(struct child_watch *saved)
{
    struct sigaction action = {.sa_handler = note_child_change, .sa_flags = SA_RESTART};
    sigset_t blocked;

    sigemptyset(&blocked);
    sigaddset(&blocked, SIGCHLD);
    sigaddset(&blocked, SIGINT);
    sigprocmask(SIG_BLOCK, &blocked, &saved->mask);
    sigemptyset(&action.sa_mask);
    sigaction(SIGCHLD, &action, &saved->action);
    child_changed = 1;
}

static void unwatch_children(const struct child_watch *saved)
{
    sigaction(SIGCHLD, &saved->action, NULL);
    sigprocmask(SIG_SETMASK, &saved->mask, NULL);
}

static void call_previous_child_handler(const struct child_watch *saved)
{
    if (!(saved->action.sa_flags & SA_SIGINFO)
        && saved->action.sa_handler != SIG_DFL
        && saved->action.sa_handler != SIG_IGN)
        saved->action.sa_handler(SIGCHLD);
}

static int wait_for_input(const struct child_watch *saved)
{
    sigset_t mask = saved->mask;
    fd_set input;

    sigdelset(&mask, SIGCHLD);
    sigdelset(&mask, SIGINT);
    FD_ZERO(&input);
    FD_SET(STDIN_FILENO, &input);
    return pselect(STDIN_FILENO + 1, &input, NULL, NULL, NULL, &mask);
}

static const struct child_watch *watch;

static bool check_pending_interrupt(void)
{
    sigset_t set;

    if (sigpending(&set) == 0 && sigismember(&set, SIGINT) == 1) {
        sigemptyset(&set);
        sigaddset(&set, SIGINT);
        sigprocmask(SIG_UNBLOCK, &set, NULL);
        sigprocmask(SIG_BLOCK, &set, NULL);
    }
    return interrupted;
}

static int read_key(FILE *stream)
{
    bool empty = false;

    (void)stream;
    while (!check_pending_interrupt()) {
        unsigned char key;
        ssize_t length = read(STDIN_FILENO, &key, 1);

        if (length == 1)
            return check_pending_interrupt() ? EOF : key;
        if ((length < 0 && errno != EINTR && errno != EAGAIN)
            || (length == 0 && empty)) {
            terminal_is_gone = true;
            return EOF;
        }
        empty = wait_for_input(watch) > 0 && length == 0;
    }
    return EOF;
}

static const int signals_ending_shell[] = {
    SIGHUP, SIGQUIT, SIGPIPE, SIGALRM, SIGTERM, SIGUSR1, SIGUSR2,
    SIGXCPU, SIGXFSZ, SIGVTALRM, SIGPROF,
};
#define ENDING_SIGNAL_COUNT (sizeof signals_ending_shell / sizeof *signals_ending_shell)

static struct termios settings_before_editing;
static volatile sig_atomic_t marks_pasted_text;

static void restore_terminal_and_end(int signal)
{
    static const char stop_marking[] = "\033[?2004l\r";
    struct sigaction standard = {.sa_handler = SIG_DFL};

    if (marks_pasted_text)
        (void)!write(STDERR_FILENO, stop_marking, sizeof stop_marking - 1);
    tcsetattr(STDIN_FILENO, TCSANOW, &settings_before_editing);
    sigemptyset(&standard.sa_mask);
    sigaction(signal, &standard, NULL);
    raise(signal);
}

static void replace_signal_action(void (*from)(int), void (*to)(int))
{
    struct sigaction replacing = {.sa_handler = to};

    sigfillset(&replacing.sa_mask);
    for (size_t i = 0; i < ENDING_SIGNAL_COUNT; i++) {
        struct sigaction current;

        if (sigaction(signals_ending_shell[i], NULL, &current) == 0
            && !(current.sa_flags & SA_SIGINFO) && current.sa_handler == from)
            sigaction(signals_ending_shell[i], &replacing, NULL);
    }
}

static void guard_terminal(void)
{
    if (tcgetattr(STDIN_FILENO, &settings_before_editing) == 0)
        replace_signal_action(SIG_DFL, restore_terminal_and_end);
}

static void stop_guarding_terminal(void)
{
    replace_signal_action(restore_terminal_and_end, SIG_DFL);
    marks_pasted_text = 0;
}

static void prepare_terminal(int meta)
{
    const char *marking = rl_variable_value("enable-bracketed-paste");
    struct termios settings;

    marks_pasted_text = marking && strcmp(marking, "on") == 0;
    rl_prep_terminal(meta);
    if (tcgetattr(STDIN_FILENO, &settings) == 0) {
        settings.c_cc[VMIN] = 0;
        settings.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSANOW, &settings);
    }
}

static char *mark_invisible_sequences(const char *prompt)
{
    char *marked = malloc(strlen(prompt) * 3 + 1);
    char *end = marked;

    if (!marked)
        return NULL;
    while (*prompt) {
        size_t length = 0;

        if (prompt[0] == '\033' && prompt[1] == '[') {
            length = 2 + strspn(prompt + 2, "0123456789;:?");
            length += prompt[length] != '\0';
        }
        if (length == 0) {
            *end++ = *prompt++;
            continue;
        }
        *end++ = RL_PROMPT_START_IGNORE;
        memcpy(end, prompt, length);
        end += length;
        prompt += length;
        *end++ = RL_PROMPT_END_IGNORE;
    }
    *end = '\0';
    return marked;
}

static ssize_t read_line_without_editor(char **line, size_t *capacity, const char *prompt)
{
    ssize_t length;

    if (sh_editor_take_interrupt()) {
        fputc('\n', stderr);
        return SH_EDITOR_INTERRUPTED;
    }
    fputs(prompt, stderr);
    length = getline(line, capacity, stdin);
    return length;
}

static void show_finished_jobs(struct sh_jobs *jobs)
{
    if (!jobs)
        return;
    sh_jobs_reap(jobs);
    if (jobs->notify_now && sh_jobs_have_changes(jobs)) {
        rl_clear_visible_line();
        sh_jobs_notify(jobs, stderr);
        rl_on_new_line();
        rl_redisplay();
    }
}

static void read_keys_until_line_is_ready(const struct child_watch *saved, struct sh_jobs *jobs)
{
    while (!interrupted && !ready && !terminal_is_gone) {
        if (child_changed) {
            child_changed = 0;
            call_previous_child_handler(saved);
            show_finished_jobs(jobs);
        }
        if (wait_for_input(saved) > 0)
            rl_callback_read_char();
        else if (errno != EINTR)
            break;
    }
}

ssize_t sh_editor_getline(char **line, size_t *capacity,
                          enum sh_editor_purpose purpose, const char *prompt,
                          struct sh_jobs *jobs)
{
    char *marked;
    int inhibited = rl_inhibit_completion;
    struct child_watch saved;
    ssize_t result = -1;

    if (next_line && !interrupted)
        return take_pasted_line(line, capacity);
    sh_editor_discard();
    if (!isatty(STDIN_FILENO))
        return read_line_without_editor(line, capacity, prompt);

    ready = false;
    terminal_is_gone = false;
    ready_line = NULL;
    continuing = purpose != SH_EDITOR_COMMAND;
    if (purpose == SH_EDITOR_TEXT)
        rl_inhibit_completion = 1;
    rl_catch_signals = 0;
    rl_outstream = stderr;
    rl_getc_function = read_key;
    rl_prep_term_function = prepare_terminal;
    marked = mark_invisible_sequences(prompt);
    guard_terminal();
    rl_callback_handler_install(marked ? marked : prompt, receive_finished_line);
    free(marked);
    watch_children(&saved);
    watch = &saved;
    read_keys_until_line_is_ready(&saved, jobs);
    if (!ready || interrupted) {
        rl_free_line_state();
        rl_callback_sigcleanup();
        rl_callback_handler_remove();
    }
    stop_guarding_terminal();
    unwatch_children(&saved);
    rl_inhibit_completion = inhibited;
    if (sh_editor_take_interrupt()) {
        fputc('\n', stderr);
        result = SH_EDITOR_INTERRUPTED;
    } else if (ready_line) {
        pasted = ready_line;
        next_line = pasted;
        result = take_pasted_line(line, capacity);
    }
    return result;
}
