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

/* Compounds and functions within each other, for the sake of the C stack. */
#define MAX_DEPTH 1000

int sh_compound_abandon(struct sh_state *state)
{
    if (state->interactive)
        state->jump = SH_JUMP_INTERRUPT;
    else
        state->exit_requested = true;
    return 1;
}

void sh_compound_failed(struct sh_state *state)
{
    if (state->jump == SH_JUMP_NONE && state->tested == 0 && sh_option_on(state, SH_ERREXIT))
        state->exit_requested = true;
}

bool sh_compound_enter(struct sh_state *state)
{
    if (state->depth >= MAX_DEPTH) {
        fputs("42sh: commands nested too deeply\n", stderr);
        /* Without this, every caller would go on and fail again. */
        state->last_status = sh_compound_abandon(state);
        return false;
    }
    state->depth++;
    return true;
}

void sh_compound_leave(struct sh_state *state)
{
    state->depth--;
}

void sh_compound_check(struct sh_state *state)
{
    int signal = 0;

    if (state->jobs) {
        signal = state->jobs->interruption;
        /* What reads the commands has to know of an interrupt, too. */
        if (signal != SIGINT)
            state->jobs->interruption = 0;
    }
    sh_trap_run(state);
    if (!state->interactive) {
        /* The keyboard reached only the job in a process group of its own. */
        if (signal == SIGINT && !sh_trap_is_set(SIGINT))
            state->exit_requested = true;
        return;
    }
    if (sh_editor_take_interrupt() && !sh_trap_is_set(SIGINT)) {
        signal = SIGINT;
        state->last_status = 128 + SIGINT;
        if (state->jobs)
            state->jobs->interruption = SIGINT;
        fputc('\n', stderr);
    }
    /* A loop would go on right after its command was stopped. */
    if (signal == SIGINT || (signal && state->loops > 0))
        state->jump = SH_JUMP_INTERRUPT;
}

/* After a part of a loop: does the loop end here? Takes a jump that ends here. */
static bool loop_ends(struct sh_state *state)
{
    bool ends;

    if (state->exit_requested)
        return true;
    if (state->jump == SH_JUMP_NONE)
        return false;
    if (state->jump == SH_JUMP_RETURN || state->jump == SH_JUMP_INTERRUPT
        || --state->jump_count > 0)
        return true;
    ends = state->jump == SH_JUMP_BREAK;
    state->jump = SH_JUMP_NONE;
    return ends;
}

/* Between two rounds, collect what has ended, as between two lines. */
static void next_round(struct sh_state *state)
{
    if (state->jobs) {
        sh_jobs_reap(state->jobs);
        if (!state->interactive)
            sh_jobs_notify(state->jobs, NULL);
    }
    sh_compound_check(state);
}

static int run_while(struct sh_state *state, const struct sh_node *node)
{
    const struct sh_node *parts = node->left;
    bool until = node->kind == SH_UNTIL;
    int status = 0;

    for (;;) {
        bool jumped;

        state->tested++;
        sh_execute(state, parts->left);
        state->tested--;
        jumped = state->jump != SH_JUMP_NONE;
        if (loop_ends(state))
            return state->jump == SH_JUMP_NONE && !state->exit_requested ? 0
                                                                         : state->last_status;
        if (jumped)
            continue;
        if ((state->last_status == 0) == until)
            return status;
        status = sh_execute(state, parts->right);
        if (loop_ends(state))
            return status;
        next_round(state);
    }
}

static int run_for(struct sh_state *state, const struct sh_node *node)
{
    struct sh_fields fields = {0};
    int status = 0;

    for (size_t i = 1; i < node->word_count; i++) {
        if (!sh_expand_fields(state, node->words[i], &fields, NULL)) {
            sh_fields_destroy(&fields);
            return sh_compound_abandon(state);
        }
    }
    for (size_t i = 0; i < fields.count; i++) {
        if (!sh_var_writable(state, node->words[0])) {
            status = sh_compound_abandon(state);
            break;
        }
        if (!sh_var_set(state, node->words[0], fields.items[i], false)) {
            fputs("42sh: out of memory\n", stderr);
            status = 1;
            break;
        }
        status = sh_execute(state, node->left);
        if (loop_ends(state))
            break;
        next_round(state);
        if (loop_ends(state))
            break;
    }
    sh_fields_destroy(&fields);
    return status;
}

/* The first item with a pattern for the subject. False if an expansion failed. */
static bool choose_item(struct sh_state *state, const struct sh_node *node,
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

    if (!choose_item(state, node, &item))
        return sh_compound_abandon(state);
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

        state->tested++;
        status = sh_execute(state, parts->left);
        state->tested--;
        if (state->jump != SH_JUMP_NONE || state->exit_requested)
            return status;
        if (status == 0)
            return sh_execute(state, parts->right->left);
        if (!otherwise)
            return 0;
        if (otherwise->kind != SH_IF || otherwise->end > 0)
            return sh_execute(state, otherwise);
        /* An elif, which has no place in the source of its own. */
        node = otherwise;
    }
}

int sh_compound_run(struct sh_state *state, const struct sh_node *node)
{
    bool loop = node->kind == SH_WHILE || node->kind == SH_UNTIL || node->kind == SH_FOR;
    int status;

    if (!sh_compound_enter(state))
        return 1;
    state->loops += loop;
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
    state->loops -= loop;
    sh_compound_leave(state);
    return status;
}

int sh_compound_define(struct sh_state *state, const struct sh_node *node)
{
    if (sh_function_define(node->words[0], node->left,
            state->command_line ? state->command_line : "", state->line))
        return 0;
    fputs("42sh: out of memory\n", stderr);
    return 1;
}

/* Builtins */

/* Read the operand, if any. False after a diagnostic. */
static bool read_number(char *const argv[], int *number)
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

    if (!read_number(argv, &count))
        return 1;
    if (count == 0) {
        fprintf(stderr, "42sh: %s: 0: loop count out of range\n", argv[0]);
        return 1;
    }
    if (state->loops == 0) {
        fprintf(stderr, "42sh: %s: only meaningful in a loop\n", argv[0]);
        return 0;
    }
    state->jump = argv[0][0] == 'b' ? SH_JUMP_BREAK : SH_JUMP_CONTINUE;
    state->jump_count = (unsigned)count < state->loops ? (unsigned)count : state->loops;
    return 0;
}

int sh_return_builtin(struct sh_state *state, char *const argv[])
{
    int status = state->last_status;

    if (!read_number(argv, &status))
        status = 2;
    if (state->functions == 0) {
        fputs("42sh: return: only meaningful in a function\n", stderr);
        return 1;
    }
    state->jump = SH_JUMP_RETURN;
    return status & 255;
}

int sh_shift_builtin(struct sh_state *state, char *const argv[])
{
    int count = 1;

    if (!read_number(argv, &count))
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
