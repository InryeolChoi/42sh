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
#include <unistd.h>

#include <readline/readline.h>

static volatile sig_atomic_t interrupted;
static volatile sig_atomic_t child_changed;
static char *ready_line;
static bool continuing;
static bool ready;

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
    rl_callback_handler_remove();
}

static ssize_t copy_line(char **line, size_t *capacity)
{
    size_t length = strlen(ready_line);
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
    memcpy(*line, ready_line, length);
    (*line)[length++] = '\n';
    (*line)[length] = '\0';
    return (ssize_t)length;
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

ssize_t sh_editor_getline(char **line, size_t *capacity, bool continued,
                          struct sh_jobs *jobs)
{
    struct child_watch saved;
    ssize_t result = -1;

    ready = false;
    ready_line = NULL;
    continuing = continued;
    rl_catch_signals = 0;
    rl_outstream = stderr;
    rl_callback_handler_install(continued ? "> " : "42sh$ ", receive);
    watch_children(&saved);
    while (!interrupted && !ready) {
        if (child_changed) {
            child_changed = 0;
            notify_owner(&saved);
            if (jobs)
                sh_jobs_reap(jobs);
        }
        if (wait_for_input(&saved) > 0)
            rl_callback_read_char();
        else if (errno != EINTR)
            break;
    }
    unwatch_children(&saved);
    if (!ready) {
        rl_free_line_state();
        rl_callback_handler_remove();
    }
    if (sh_editor_take_interrupt()) {
        fputc('\n', stderr);
        result = SH_EDITOR_INTERRUPTED;
    } else if (ready_line) {
        result = copy_line(line, capacity);
    }
    free(ready_line);
    return result;
}
