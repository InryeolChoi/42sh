#include "compound.h"
#include "editor.h"
#include "expansion.h"
#include "function.h"
#include "jobs.h"
#include "options.h"
#include "trap.h"

#include <errno.h>
#include <fnmatch.h>
#include <limits.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>

#define MAX_DEPTH 1000

int sh_stop_after_error(struct sh_state *state)
{
    if (state->interactive)
        state->jump = SH_JUMP_INTERRUPT;
    else
        state->exit_requested = true;
    return 1;
}

void sh_apply_errexit(struct sh_state *state)
{
    if (state->jump == SH_JUMP_NONE && state->errexit_suspended == 0
        && sh_option_on(state, SH_ERREXIT))
        state->exit_requested = true;
}

bool sh_nesting_enter(struct sh_state *state)
{
    if (state->nesting_depth >= MAX_DEPTH) {
        fputs("42sh: commands nested too deeply\n", stderr);
        state->last_status = sh_stop_after_error(state);
        return false;
    }
    state->nesting_depth++;
    return true;
}

void sh_nesting_leave(struct sh_state *state)
{
    state->nesting_depth--;
}

static bool interrupt_is_ignored(void)
{
    struct sigaction action;

    return sigaction(SIGINT, NULL, &action) == 0 && action.sa_handler == SIG_IGN;
}

static bool trap_lets_commands_continue(const struct sh_state *state)
{
    if (!state->interactive)
        return sh_trap_is_set(SIGINT);
    return (sh_trap_is_set(SIGINT) || interrupt_is_ignored())
        && state->loop_depth == 0 && state->jump != SH_JUMP_INTERRUPT;
}

void sh_handle_interruption(struct sh_state *state)
{
    int signal = 0;

    if (state->jobs) {
        signal = state->jobs->interruption;
        if (signal == SIGINT && trap_lets_commands_continue(state))
            signal = 0;
        if (signal != SIGINT || !state->interactive)
            state->jobs->interruption = 0;
    }
    sh_trap_run_pending(state);
    if (!state->interactive) {
        if (signal == SIGINT) {
            state->last_status = 128 + SIGINT;
            state->exit_requested = true;
        }
        return;
    }
    if (sh_editor_take_interrupt() && !sh_trap_is_set(SIGINT)) {
        signal = SIGINT;
        if (state->jobs)
            state->jobs->interruption = SIGINT;
        fputc('\n', stderr);
    }
    if (signal == SIGINT)
        state->last_status = 128 + SIGINT;
    if (signal == SIGINT) {
        state->jump = SH_JUMP_INTERRUPT;
    } else if (signal && state->loop_depth > 0) {
        state->jump = SH_JUMP_STOPPED;
        state->jump_count = state->loop_depth;
    }
}

static bool loop_should_end(struct sh_state *state)
{
    bool ends;

    if (state->exit_requested)
        return true;
    if (state->jump == SH_JUMP_NONE)
        return false;
    if (state->jump == SH_JUMP_RETURN || state->jump == SH_JUMP_INTERRUPT
        || --state->jump_count > 0)
        return true;
    ends = state->jump == SH_JUMP_BREAK || state->jump == SH_JUMP_STOPPED;
    state->jump = SH_JUMP_NONE;
    return ends;
}

static void collect_finished_jobs(struct sh_state *state)
{
    if (state->jobs) {
        sh_jobs_reap(state->jobs);
        if (!state->interactive)
            sh_jobs_notify(state->jobs, NULL);
    }
    sh_handle_interruption(state);
}

static int run_while(struct sh_state *state, const struct sh_node *node)
{
    const struct sh_node *parts = node->left;
    bool until = node->kind == SH_UNTIL;
    int status = 0;

    for (;;) {
        bool jumped;
        enum sh_jump jump;

        state->errexit_suspended++;
        sh_execute(state, parts->left);
        state->errexit_suspended--;
        jumped = state->jump != SH_JUMP_NONE;
        jump = state->jump;
        if (loop_should_end(state)) {
            if (jump == SH_JUMP_STOPPED)
                return until ? state->last_status : status;
            if (state->jump == SH_JUMP_NONE && !state->exit_requested)
                return 0;
            return state->last_status;
        }
        if (jumped)
            continue;
        if ((state->last_status == 0) == until)
            return status;
        status = sh_execute(state, parts->right);
        jump = state->jump;
        if (loop_should_end(state)) {
            if (jump == SH_JUMP_STOPPED)
                return state->last_status;
            return status;
        }
        collect_finished_jobs(state);
    }
}

static int run_for(struct sh_state *state, const struct sh_node *node)
{
    struct sh_fields fields = {0};
    int status = 0;

    for (size_t i = 1; i < node->word_count; i++) {
        if (!sh_expand_fields(state, node->words[i], &fields, NULL)) {
            sh_fields_destroy(&fields);
            return sh_stop_after_error(state);
        }
    }
    for (size_t i = 0; i < fields.count; i++) {
        if (!sh_var_is_writable(state, node->words[0])) {
            status = sh_stop_after_error(state);
            break;
        }
        if (!sh_var_set(state, node->words[0], fields.items[i], false)) {
            fputs("42sh: out of memory\n", stderr);
            status = 1;
            break;
        }
        status = sh_execute(state, node->left);
        if (loop_should_end(state))
            break;
        collect_finished_jobs(state);
        if (loop_should_end(state))
            break;
    }
    sh_fields_destroy(&fields);
    return status;
}

static bool find_matching_case_item(struct sh_state *state, const struct sh_node *node,
    const struct sh_node **chosen)
{
    char *subject = sh_expand_string(state, node->words[0]);
    bool ok = subject != NULL;

    *chosen = NULL;
    for (const struct sh_node *item = node->left; ok && item && !*chosen; item = item->right) {
        for (size_t i = 0; ok && i < item->word_count && !*chosen; i++) {
            char *pattern = sh_expand_pattern(state, item->words[i]);

            ok = pattern != NULL;
            if (ok && fnmatch(pattern, subject, 0) == 0)
                *chosen = item;
            free(pattern);
        }
    }
    free(subject);
    return ok;
}

static int run_case(struct sh_state *state, const struct sh_node *node)
{
    const struct sh_node *item;
    int status = 0;

    if (!find_matching_case_item(state, node, &item))
        return sh_stop_after_error(state);
    for (; item; item = item->right) {
        status = item->left ? sh_execute(state, item->left) : 0;
        if (!item->falls_through || state->jump != SH_JUMP_NONE || state->exit_requested)
            break;
    }
    return status;
}

static int run_if(struct sh_state *state, const struct sh_node *node)
{
    for (;;) {
        const struct sh_node *parts = node->left;
        const struct sh_node *otherwise = parts->right->right;
        int status;

        state->errexit_suspended++;
        status = sh_execute(state, parts->left);
        state->errexit_suspended--;
        if (state->jump != SH_JUMP_NONE || state->exit_requested)
            return status;
        if (status == 0)
            return sh_execute(state, parts->right->left);
        if (!otherwise)
            return 0;
        if (otherwise->kind != SH_IF || otherwise->end > 0)
            return sh_execute(state, otherwise);
        node = otherwise;
    }
}

int sh_run_compound(struct sh_state *state, const struct sh_node *node)
{
    bool loop = node->kind == SH_WHILE || node->kind == SH_UNTIL || node->kind == SH_FOR;
    int status;

    if (!sh_nesting_enter(state))
        return 1;
    state->loop_depth += loop;
    switch (node->kind) {
    case SH_IF:
        status = run_if(state, node);
        break;
    case SH_WHILE:
    case SH_UNTIL:
        status = run_while(state, node);
        break;
    case SH_FOR:
        status = run_for(state, node);
        break;
    case SH_CASE:
        status = run_case(state, node);
        break;
    default:
        status = sh_execute(state, node->left);
        break;
    }
    state->loop_depth -= loop;
    sh_nesting_leave(state);
    return status;
}

int sh_define_function(const struct sh_state *state, const struct sh_node *node)
{
    if (sh_function_define(node->words[0], node->left,
            state->command_line ? state->command_line : "", state->line))
        return 0;
    fputs("42sh: out of memory\n", stderr);
    return 1;
}

static bool parse_count_operand(char *const argv[], int *number)
{
    char *end;
    long value;

    if (!argv[1])
        return true;
    errno = 0;
    value = strtol(argv[1], &end, 10);
    if (errno || end == argv[1] || *end || value < 0 || value > INT_MAX) {
        fprintf(stderr, "42sh: %s: %s: numeric argument required\n", argv[0], argv[1]);
        return false;
    }
    if (argv[2]) {
        fprintf(stderr, "42sh: %s: too many arguments\n", argv[0]);
        return false;
    }
    *number = (int)value;
    return true;
}

int sh_break_builtin(struct sh_state *state, char *const argv[])
{
    int count = 1;

    if (!parse_count_operand(argv, &count))
        return 1;
    if (count == 0) {
        fprintf(stderr, "42sh: %s: 0: loop count out of range\n", argv[0]);
        return 1;
    }
    if (state->loop_depth == 0) {
        fprintf(stderr, "42sh: %s: only meaningful in a loop\n", argv[0]);
        return 0;
    }
    if (strcmp(argv[0], "break") == 0)
        state->jump = SH_JUMP_BREAK;
    else
        state->jump = SH_JUMP_CONTINUE;
    state->jump_count = (unsigned)count;
    if (state->jump_count > state->loop_depth)
        state->jump_count = state->loop_depth;
    return 0;
}

int sh_return_builtin(struct sh_state *state, char *const argv[])
{
    int status = state->last_status;

    if (!parse_count_operand(argv, &status))
        status = 2;
    if (state->function_depth == 0) {
        fputs("42sh: return: only meaningful in a function\n", stderr);
        return 1;
    }
    state->jump = SH_JUMP_RETURN;
    return status & 255;
}

int sh_shift_builtin(struct sh_state *state, char *const argv[])
{
    int count = 1;

    if (!parse_count_operand(argv, &count))
        return 1;
    if ((size_t)count > state->params.count) {
        fputs("42sh: shift: shift count out of range\n", stderr);
        return 1;
    }
    if (count > 0) {
        state->params.items += count;
        state->params.count -= (size_t)count;
    }
    return 0;
}
