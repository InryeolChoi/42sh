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

/* The command to run in place of the line, or null. */
static char *replacement;

/*
 * Leave the line to an editor, or the command of the history with the number that
 * was typed before the key. fc does the rest, so the line goes to the history. An
 * alias must not change what is run.
 */
static int edit_line(int count, int key)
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
    return replacement ? rl_newline(1, key) : rl_ding();
}

void sh_editor_init(void)
{
    rl_readline_name = "42sh";
    rl_outstream = stderr;
    rl_initialize();
    rl_add_defun("edit-and-execute-command", edit_line, -1);
    rl_bind_key_if_unbound_in_map('v', edit_line, vi_movement_keymap);
    rl_bind_keyseq_if_unbound_in_map("\\C-x\\C-e", edit_line, emacs_standard_keymap);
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

static void receive(char *line)
{
    if (replacement) {
        free(line);
        line = replacement;
        replacement = NULL;
    }
    ready_line = line;
    ready = true;
    /* An interrupt ends the line early; there is more to clean up then. */
    if (!interrupted)
        rl_callback_handler_remove();
}

/*
 * Text that is pasted, or recalled from the history, can have several lines. Then
 * the others wait here: next_line is where the next one begins in pasted, or null.
 */
static char *pasted;
static char *next_line;

void sh_editor_discard(void)
{
    free(pasted);
    pasted = NULL;
    next_line = NULL;
}

static ssize_t copy_line(char **line, size_t *capacity, const char *text)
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

/* Take the next line of the pasted text, which must have one. */
static ssize_t take_pasted(char **line, size_t *capacity)
{
    char *text = next_line;
    char *end = strchr(text, '\n');
    ssize_t result;

    next_line = end ? end + 1 : NULL;
    if (end)
        *end = '\0';
    result = copy_line(line, capacity, text);
    if (!next_line || result < 0)
        sh_editor_discard();
    return result;
}

static void note_child(int signum)
{
    (void)signum;
    child_changed = 1;
}

/* What to restore after watching for children. */
struct child_watch {
    struct sigaction action;
    sigset_t mask;
};

/*
 * Only while waiting for input is SIGCHLD handled. It and SIGINT are then only
 * delivered within pselect, so that neither is missed just before the shell goes
 * to sleep.
 */
static void watch_children(struct child_watch *saved)
{
    struct sigaction action = {.sa_handler = note_child, .sa_flags = SA_RESTART};
    sigset_t blocked;

    sigemptyset(&blocked);
    sigaddset(&blocked, SIGCHLD);
    sigaddset(&blocked, SIGINT);
    sigprocmask(SIG_BLOCK, &blocked, &saved->mask);
    sigemptyset(&action.sa_mask);
    sigaction(SIGCHLD, &action, &saved->action);
    /* A child may have ended before this. */
    child_changed = 1;
}

static void unwatch_children(const struct child_watch *saved)
{
    sigaction(SIGCHLD, &saved->action, NULL);
    sigprocmask(SIG_SETMASK, &saved->mask, NULL);
}

/*
 * Children other than jobs belong to the handler that the watch replaced. Run it
 * here, where SIGCHLD is blocked, just as if the signal had come to it.
 */
static void notify_owner(const struct child_watch *saved)
{
    if (!(saved->action.sa_flags & SA_SIGINFO)
        && saved->action.sa_handler != SIG_DFL
        && saved->action.sa_handler != SIG_IGN)
        saved->action.sa_handler(SIGCHLD);
}

/* Sleep until there is input or a signal. Returns as pselect does. */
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

/* The watch during sh_editor_getline, for the function Readline calls. */
static const struct child_watch *watch;

/* Let a pending interrupt in. True if there was one, now or before. */
static bool admit_interrupt(void)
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

/*
 * Read a key. The terminal discards its input at an interrupt, so there may be
 * none left although pselect saw some. SIGINT is blocked, so a read that waited
 * then would take the next line and lose it to the interrupt.
 */
static int read_key(FILE *stream)
{
    bool empty = false;

    (void)stream;
    while (!admit_interrupt()) {
        unsigned char key;
        ssize_t length = read(STDIN_FILENO, &key, 1);

        if (length == 1)
            return admit_interrupt() ? EOF : key;
        /* Ready but empty twice in a row: the terminal is gone. */
        if ((length < 0 && errno != EINTR && errno != EAGAIN)
            || (length == 0 && empty)) {
            terminal_is_gone = true;
            return EOF;
        }
        empty = wait_for_input(watch) > 0 && length == 0;
    }
    return EOF;
}

/* Readline's settings, but a read returns at once if there is no input. */
static void prepare_terminal(int meta)
{
    struct termios settings;

    rl_prep_terminal(meta);
    if (tcgetattr(STDIN_FILENO, &settings) == 0) {
        settings.c_cc[VMIN] = 0;
        settings.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSANOW, &settings);
    }
}

/*
 * Tell Readline which bytes take no place: a sequence of the terminal, such as for a
 * colour. Without that it would be wrong about where the cursor is.
 */
static char *mark_sequences(const char *prompt)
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

/* With -i the input can be something else than a terminal. */
static ssize_t read_plain(char **line, size_t *capacity, const char *prompt)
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

ssize_t sh_editor_getline(char **line, size_t *capacity,
                          enum sh_editor_purpose purpose, const char *prompt,
                          struct sh_jobs *jobs)
{
    char *marked;
    int inhibited = rl_inhibit_completion;
    struct child_watch saved;
    ssize_t result = -1;

    if (next_line && !interrupted)
        return take_pasted(line, capacity);
    sh_editor_discard();
    if (!isatty(STDIN_FILENO))
        return read_plain(line, capacity, prompt);

    ready = false;
    terminal_is_gone = false;
    ready_line = NULL;
    continuing = purpose != SH_EDITOR_COMMAND;
    /* Tabs are part of the text, and "<<-" removes them. */
    if (purpose == SH_EDITOR_TEXT)
        rl_inhibit_completion = 1;
    rl_catch_signals = 0;
    rl_outstream = stderr;
    rl_getc_function = read_key;
    rl_prep_term_function = prepare_terminal;
    marked = mark_sequences(prompt);
    rl_callback_handler_install(marked ? marked : prompt, receive);
    free(marked);
    watch_children(&saved);
    watch = &saved;
    while (!interrupted && !ready && !terminal_is_gone) {
        if (child_changed) {
            child_changed = 0;
            notify_owner(&saved);
            if (jobs)
                sh_jobs_reap(jobs);
            if (jobs && jobs->notify_now && sh_jobs_have_news(jobs)) {
                rl_clear_visible_line();
                sh_jobs_notify(jobs, stderr);
                rl_on_new_line();
                rl_redisplay();
            }
        }
        if (wait_for_input(&saved) > 0)
            rl_callback_read_char();
        else if (errno != EINTR)
            break;
    }
    if (!ready || interrupted) {
        /* The interrupt may have come in a search or a sequence of keys. */
        rl_free_line_state();
        rl_callback_sigcleanup();
        rl_callback_handler_remove();
    }
    unwatch_children(&saved);
    rl_inhibit_completion = inhibited;
    if (sh_editor_take_interrupt()) {
        fputc('\n', stderr);
        result = SH_EDITOR_INTERRUPTED;
    } else if (ready_line) {
        pasted = ready_line;
        next_line = pasted;
        result = take_pasted(line, capacity);
    }
    return result;
}
