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

struct trap {
    char *action;
    bool inherited;
    bool running;
    bool known;
    struct sigaction before;
};

static struct trap traps[SH_SIGNAL_LIMIT];
static volatile sig_atomic_t arrived[SH_SIGNAL_LIMIT];
static volatile sig_atomic_t any_arrived;

static pid_t owner;
static bool interactive;

static struct sh_state *shell_state;
static bool ignored_at_start[SH_SIGNAL_LIMIT];
static sigset_t mask_before_fatal_signals;

static void note_signal(int signal)
{
    if (getpid() != owner) {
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
    struct sigaction action = {.sa_handler = handler, .sa_flags = SA_RESTART};

    sigemptyset(&action.sa_mask);
    sigaction(signal, &action, NULL);
}

bool sh_trap_is_set(int signal)
{
    return traps[signal].action && *traps[signal].action && !traps[signal].inherited;
}

static int pending_signal(void)
{
    for (int i = 1; any_arrived && i < SH_SIGNAL_LIMIT; i++) {
        if (arrived[i] && i != SIGCHLD)
            return i;
    }
    return 0;
}

const struct sh_jobs_traps *sh_trap_signals_ending_wait(void)
{
    static struct sh_jobs_traps watched = {.pending = pending_signal};

    sigemptyset(&watched.signals);
    for (int i = 1; i < SH_SIGNAL_LIMIT; i++) {
        if (i != SIGCHLD && sh_trap_is_set(i))
            sigaddset(&watched.signals, i);
    }
    return &watched;
}

static void clear_trap(struct trap *trap)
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

void sh_trap_reset_in_child(struct sh_state *state)
{
    shell_state = state;
    sh_fatal_signals_release();
    any_arrived = 0;
    interactive = false;
    for (int i = 0; i < SH_SIGNAL_LIMIT; i++) {
        struct trap *trap = &traps[i];

        arrived[i] = 0;
        trap->running = false;
        trap->known = false;
        if (!trap->action || trap->inherited)
            continue;
        if (i > 0 && !*trap->action) {
            set_handler(i, SIG_IGN);
            trap->before = (struct sigaction){.sa_handler = SIG_DFL};
            trap->known = true;
        } else if (i > 0) {
            struct sigaction action;

            sigaction(i, NULL, &action);
            if (action.sa_handler == note_signal)
                set_handler(i, SIG_DFL);
        }
        trap->inherited = *trap->action != '\0';
    }
}

void sh_trap_ignore_again(void)
{
    for (int i = 1; i < SH_SIGNAL_LIMIT; i++) {
        if (traps[i].action && !*traps[i].action)
            set_handler(i, SIG_IGN);
    }
}

void sh_trap_destroy(void)
{
    for (int i = 0; i < SH_SIGNAL_LIMIT; i++)
        clear_trap(&traps[i]);
}

static void end_shell_by_signal(int signal)
{
    struct sigaction standard = {.sa_handler = SIG_DFL};

    sh_fatal_signals_release();
    sigprocmask(SIG_SETMASK, &mask_before_fatal_signals, NULL);
    sh_redir_undo_all();
    sh_trap_run_exit(shell_state, shell_state->last_status);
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

static void run_action(struct sh_state *state, int signal)
{
    int status = state->last_status;
    enum sh_jump jump = state->jump;
    unsigned count = state->jump_count;
    char *action = strdup(traps[signal].action);

    if (!action) {
        fputs("42sh: trap: out of memory\n", stderr);
        return;
    }
    state->jump = SH_JUMP_NONE;
    sh_eval_source(state, action, sh_line_number(state), true);
    free(action);
    if (state->jump != SH_JUMP_NONE || state->exit_requested)
        return;
    state->last_status = status;
    state->jump = jump;
    state->jump_count = count;
}

void sh_trap_run_pending(struct sh_state *state)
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

int sh_trap_run_exit(struct sh_state *state, int status)
{
    char *action;

    state->last_status = status;
    sh_trap_run_pending(state);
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

static int parse_condition(const char *text)
{
    int signal;

    if (strcmp(text, "0") == 0 || strcmp(text, "EXIT") == 0)
        return 0;
    signal = sh_signal_number(text);
    if (signal < 0)
        fprintf(stderr, "42sh: trap: %s: no such signal\n", text);
    return signal;
}

static const char *condition_name(int signal)
{
    if (signal == 0)
        return "EXIT";
    return sh_signal_name(signal);
}

static bool print_trap(int signal)
{
    const struct trap *trap = &traps[signal];

    if (!trap->action)
        return true;
    return dprintf(STDOUT_FILENO, "trap -- ") >= 0 && sh_print_quoted(trap->action)
        && dprintf(STDOUT_FILENO, " %s\n", condition_name(signal)) >= 0;
}

static bool print_even_if_default(int signal)
{
    const char *name = condition_name(signal);
    const char *action = ignored_at_start[signal] ? "''" : "-";

    if (traps[signal].action || !name)
        return print_trap(signal);
    return dprintf(STDOUT_FILENO, "trap -- %s %s\n", action, name) >= 0;
}

static bool set_trap(const struct sh_state *state, int signal, const char *action)
{
    struct trap *trap = &traps[signal];
    char *copy = NULL;

    if (action) {
        copy = strdup(action);
        if (!copy)
            return false;
    }
    if (signal > 0 && !trap->known) {
        sigaction(signal, NULL, &trap->before);
        if (sh_fatal_signal_is_caught(signal))
            trap->before = (struct sigaction){.sa_handler = SIG_DFL};
        trap->known = true;
    }
    if (signal > 0 && trap->before.sa_handler == SIG_IGN && !state->interactive) {
        free(copy);
        return true;
    }
    owner = getpid();
    interactive = state->interactive;
    if (signal > 0 && !action)
        sigaction(signal, &trap->before, NULL);
    else if (signal > 0 && *action)
        set_handler(signal, note_signal);
    else if (signal > 0)
        set_handler(signal, SIG_IGN);
    clear_trap(trap);
    trap->action = copy;
    return true;
}

static int print_all_traps(bool even_if_default)
{
    for (int i = 0; i < SH_SIGNAL_LIMIT; i++) {
        bool ok;

        if (even_if_default)
            ok = print_even_if_default(i);
        else
            ok = print_trap(i);
        if (!ok)
            return 1;
    }
    return 0;
}

static void drop_inherited(void)
{
    for (int i = 0; i < SH_SIGNAL_LIMIT; i++) {
        if (traps[i].inherited)
            clear_trap(&traps[i]);
    }
}

static int change_traps(const struct sh_state *state, char *const conditions[], const char *action)
{
    int status = 0;

    drop_inherited();
    for (size_t i = 0; conditions[i]; i++) {
        int signal = parse_condition(conditions[i]);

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

int sh_trap_builtin(const struct sh_state *state, char *const argv[])
{
    bool listing = argv[1] && strcmp(argv[1], "-p") == 0;
    int status = 0;

    argv++;
    if (listing)
        argv++;
    if (argv[0] && strcmp(argv[0], "--") == 0)
        argv++;
    if (!argv[0])
        return print_all_traps(listing);
    if (listing) {
        for (; argv[0]; argv++) {
            int signal = parse_condition(argv[0]);

            if (signal < 0 || !print_even_if_default(signal))
                status = 1;
        }
        return status;
    }
    if (argv[0][strspn(argv[0], "0123456789")] == '\0' && *argv[0])
        return change_traps(state, argv, NULL);
    if (!argv[1]) {
        fputs("usage: trap [-p] [[action] condition ...]\n", stderr);
        return 2 | SH_SPECIAL_ERROR;
    }
    if (strcmp(argv[0], "-") == 0)
        return change_traps(state, argv + 1, NULL);
    return change_traps(state, argv + 1, argv[0]);
}
