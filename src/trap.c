#include "trap.h"
#include "builtins.h"
#include "editor.h"
#include "fatal_signal.h"
#include "jobs.h"
#include "redir.h"
#include "signals.h"

#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Entry 0 is for the end of the shell. */
struct trap {
    char *action;            /* Null if there is none, empty to ignore the signal. */
    bool inherited;          /* Only to be listed: it belongs to the parent. */
    bool running;            /* The action, which is not to interrupt itself. */
    bool known;              /* before is valid. */
    struct sigaction before; /* What the shell itself does at the signal. */
};

static struct trap traps[SH_SIGNAL_LIMIT];
static volatile sig_atomic_t arrived[SH_SIGNAL_LIMIT];
static volatile sig_atomic_t any_arrived;

/* The process that the handler is for, and whether a user is at its terminal. */
static pid_t owner;
static bool interactive;

static struct sh_state *shell_state;
static bool ignored_at_start[SH_SIGNAL_LIMIT];
static sigset_t mask_before_fatal_signals;

static void note_signal(int signal)
{
    if (getpid() != owner) {
        /* A new child has not come to its own signals yet: it must not be lost. */
        struct sigaction standard = {.sa_handler = SIG_DFL};

        sigaction(signal, &standard, NULL);
        raise(signal);
        return;
    }
    arrived[signal] = 1;
    any_arrived = 1;
    if (signal == SIGINT && interactive)
        sh_editor_interrupt(signal);
}

static void set_handler(int signal, void (*handler)(int))
{
    /* Reading and waiting go on; what is to stop for a signal looks for it. */
    struct sigaction action = {.sa_handler = handler, .sa_flags = SA_RESTART};

    sigemptyset(&action.sa_mask);
    sigaction(signal, &action, NULL);
}

bool sh_trap_is_set(int signal)
{
    return traps[signal].action && *traps[signal].action && !traps[signal].inherited;
}

/* A signal that ends a wait. That of a child is what it waits for. */
static int pending_signal(void)
{
    for (int i = 1; any_arrived && i < SH_SIGNAL_LIMIT; i++) {
        if (arrived[i] && i != SIGCHLD)
            return i;
    }
    return 0;
}

const struct sh_jobs_traps *sh_trap_watched(void)
{
    static struct sh_jobs_traps watched = {.pending = pending_signal};

    sigemptyset(&watched.signals);
    for (int i = 1; i < SH_SIGNAL_LIMIT; i++) {
        if (i != SIGCHLD && sh_trap_is_set(i))
            sigaddset(&watched.signals, i);
    }
    return &watched;
}

static void clear(struct trap *trap)
{
    free(trap->action);
    trap->action = NULL;
    trap->inherited = false;
}

void sh_trap_set_shell(struct sh_state *state)
{
    shell_state = state;
    for (int i = 1; i < SH_SIGNAL_LIMIT; i++) {
        struct sigaction action;

        ignored_at_start[i] = sigaction(i, NULL, &action) == 0 && action.sa_handler == SIG_IGN;
    }
}

void sh_trap_enter_child(struct sh_state *state)
{
    shell_state = state;
    sh_fatal_signals_release();
    any_arrived = 0;
    interactive = false;
    for (int i = 0; i < SH_SIGNAL_LIMIT; i++) {
        struct trap *trap = &traps[i];

        arrived[i] = 0;
        trap->running = false;
        /* The shell itself did something else at the signal than the child does. */
        trap->known = false;
        if (!trap->action || trap->inherited)
            continue;
        if (i > 0 && !*trap->action) {
            set_handler(i, SIG_IGN);
            trap->before = (struct sigaction){.sa_handler = SIG_DFL};
            trap->known = true;
        } else if (i > 0) {
            struct sigaction action;

            /* A background job already ignores some of them. */
            sigaction(i, NULL, &action);
            if (action.sa_handler == note_signal)
                set_handler(i, SIG_DFL);
        }
        trap->inherited = *trap->action != '\0';
    }
}

void sh_trap_keep_ignored(void)
{
    for (int i = 1; i < SH_SIGNAL_LIMIT; i++) {
        if (traps[i].action && !*traps[i].action)
            set_handler(i, SIG_IGN);
    }
}

void sh_trap_destroy(void)
{
    for (int i = 0; i < SH_SIGNAL_LIMIT; i++)
        clear(&traps[i]);
}

static void end_shell_by_signal(int signal)
{
    struct sigaction standard = {.sa_handler = SIG_DFL};

    sh_fatal_signals_release();
    sigprocmask(SIG_SETMASK, &mask_before_fatal_signals, NULL);
    sh_redir_restore_all();
    sh_trap_finish(shell_state, shell_state->last_status);
    fflush(NULL);
    sigemptyset(&standard.sa_mask);
    sigaction(signal, &standard, NULL);
    raise(signal);
    _exit(128 + signal);
}

static void update_fatal_signals(const struct sh_state *state)
{
    if (!sh_trap_is_set(0) || state->interactive) {
        sh_fatal_signals_release();
        return;
    }
    sigprocmask(SIG_SETMASK, NULL, &mask_before_fatal_signals);
    sh_fatal_signals_catch(end_shell_by_signal);
}

/* Running actions */

static void run_action(struct sh_state *state, int signal)
{
    int status = state->last_status;
    enum sh_jump jump = state->jump;
    unsigned count = state->jump_count;
    char *action = strdup(traps[signal].action); /* It can set another one. */

    if (!action) {
        fputs("42sh: trap: out of memory\n", stderr);
        return;
    }
    state->jump = SH_JUMP_NONE;
    sh_eval_source(state, action, sh_line_number(state), true);
    free(action);
    /* It can leave what it came into the middle of, too. */
    if (state->jump != SH_JUMP_NONE || state->exit_requested)
        return;
    state->last_status = status;
    state->jump = jump;
    state->jump_count = count;
}

void sh_trap_run(struct sh_state *state)
{
    bool later = false;

    if (sh_fatal_signal_received())
        end_shell_by_signal(sh_fatal_signal_received());
    if (!any_arrived)
        return;
    any_arrived = 0;
    for (int i = 1; i < SH_SIGNAL_LIMIT && !state->exit_requested; i++) {
        if (!arrived[i])
            continue;
        if (traps[i].running) {
            later = true;
            continue;
        }
        arrived[i] = 0;
        traps[i].running = true;
        if (sh_trap_is_set(i))
            run_action(state, i);
        traps[i].running = false;
    }
    if (later)
        any_arrived = 1;
}

int sh_trap_finish(struct sh_state *state, int status)
{
    char *action;

    state->last_status = status;
    sh_trap_run(state);
    if (!traps[0].action || traps[0].inherited)
        return state->last_status;
    sh_fatal_signals_release();
    action = traps[0].action;
    traps[0].action = NULL;
    status = state->last_status;
    state->exit_requested = false;
    state->exec_in_place = false;
    state->jump = SH_JUMP_NONE;
    sh_eval_source(state, action, sh_line_number(state), true);
    free(action);
    if (!state->exit_requested)
        state->last_status = status;
    state->exit_requested = true;
    return state->last_status;
}

/* The builtin */

/* 0 for the end of the shell, or -1 after a diagnostic. */
static int condition(const char *text)
{
    int signal = strcmp(text, "0") == 0 || strcmp(text, "EXIT") == 0 ? 0 : sh_signal_number(text);

    if (signal < 0)
        fprintf(stderr, "42sh: trap: %s: no such signal\n", text);
    return signal;
}

static bool print(int signal)
{
    const struct trap *trap = &traps[signal];

    if (!trap->action)
        return true;
    return dprintf(STDOUT_FILENO, "trap -- ") >= 0 && sh_print_quoted(trap->action)
        && dprintf(STDOUT_FILENO, " %s\n", signal ? sh_signal_name(signal) : "EXIT") >= 0;
}

static bool print_even_if_default(int signal)
{
    const char *name = signal ? sh_signal_name(signal) : "EXIT";
    const char *action = ignored_at_start[signal] ? "''" : "-";

    if (traps[signal].action || !name)
        return print(signal);
    return dprintf(STDOUT_FILENO, "trap -- %s %s\n", action, name) >= 0;
}

/* Set or, with a null action, reset one. False if out of memory. */
static bool set_trap(const struct sh_state *state, int signal, const char *action)
{
    struct trap *trap = &traps[signal];
    char *copy = action ? strdup(action) : NULL;

    if (action && !copy)
        return false;
    if (signal > 0 && !trap->known) {
        sigaction(signal, NULL, &trap->before);
        if (sh_fatal_signal_is_caught(signal))
            trap->before = (struct sigaction){.sa_handler = SIG_DFL};
        trap->known = true;
    }
    /* What was ignored before the shell began is not up to a script. */
    if (signal > 0 && trap->before.sa_handler == SIG_IGN && !state->interactive) {
        free(copy);
        return true;
    }
    owner = getpid();
    interactive = state->interactive;
    if (signal > 0 && !action)
        sigaction(signal, &trap->before, NULL);
    else if (signal > 0)
        set_handler(signal, *action ? note_signal : SIG_IGN);
    clear(trap);
    trap->action = copy;
    return true;
}

static int print_all(bool even_if_default)
{
    for (int i = 0; i < SH_SIGNAL_LIMIT; i++) {
        if (!(even_if_default ? print_even_if_default(i) : print(i)))
            return 1;
    }
    return 0;
}

/* From the first change on, a subshell has traps of its own. */
static void drop_inherited(void)
{
    for (int i = 0; i < SH_SIGNAL_LIMIT; i++) {
        if (traps[i].inherited)
            clear(&traps[i]);
    }
}

static int change(const struct sh_state *state, char *const conditions[], const char *action)
{
    int status = 0;

    drop_inherited();
    for (size_t i = 0; conditions[i]; i++) {
        int signal = condition(conditions[i]);

        if (signal < 0) {
            status = 1;
        } else if (!set_trap(state, signal, action)) {
            fputs("42sh: trap: out of memory\n", stderr);
            status = 1;
        }
    }
    update_fatal_signals(state);
    return status;
}

int sh_trap_builtin(struct sh_state *state, char *const argv[])
{
    bool listing = argv[1] && strcmp(argv[1], "-p") == 0;
    int status = 0;

    argv += listing ? 2 : 1;
    if (argv[0] && strcmp(argv[0], "--") == 0)
        argv++;
    if (!argv[0])
        return print_all(listing);
    if (listing) {
        for (; argv[0]; argv++) {
            int signal = condition(argv[0]);

            if (signal < 0 || !print_even_if_default(signal))
                status = 1;
        }
        return status;
    }
    /* With a number first there is no action. */
    if (argv[0][strspn(argv[0], "0123456789")] == '\0' && *argv[0])
        return change(state, argv, NULL);
    if (!argv[1]) {
        fputs("usage: trap [-p] [[action] condition ...]\n", stderr);
        return 2 | SH_SPECIAL_ERROR;
    }
    return change(state, argv + 1, strcmp(argv[0], "-") == 0 ? NULL : argv[0]);
}
