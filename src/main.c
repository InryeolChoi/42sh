#include "shell.h"
#include "builtins.h"
#include "alias.h"
#include "completion.h"
#include "editor.h"
#include "function.h"
#include "hash.h"
#include "jobs.h"
#include "options.h"
#include "script.h"
#include "sh_history.h"
#include "startup.h"
#include "trap.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct commands {
    const char *text;
    char *script;
};

static void print_usage(void)
{
    fputs("usage: 42sh [-+abCefhimnuvx] [-+o option] [script [argument ...]]\n"
          "       42sh [options] -c command [name [argument ...]]\n"
          "       42sh [options] -s [argument ...]\n", stderr);
}

static int read_arguments(struct sh_state *state, char **arguments, struct commands *commands)
{
    struct sh_start start = {0};
    size_t used = 0;
    bool ended;
    int status = 0;

    if (*arguments) {
        state->name = *arguments++;
        status = sh_options_parse(state, arguments, &used, &ended, &start);
        arguments += used;
    }
    if (status != 0 || (start.command && !*arguments)) {
        print_usage();
        return 2;
    }
    if (start.command) {
        commands->text = *arguments++;
    } else if (*arguments && !start.input) {
        commands->script = sh_script_read(*arguments, &status);
        if (!commands->script)
            return status;
        commands->text = commands->script;
    }
    state->reads_input = !commands->text;
    if (!start.input && *arguments)
        state->name = *arguments++;
    state->params.items = arguments;
    while (arguments[state->params.count])
        state->params.count++;
    state->interactive = start.interactive
        || (!commands->text && isatty(STDIN_FILENO) && isatty(STDERR_FILENO));
    state->started_interactive = state->interactive;
    return 0;
}

static void start_jobs(struct sh_state *state, struct sh_jobs *jobs)
{
    int terminal = -1;

    if (state->interactive && isatty(STDIN_FILENO))
        terminal = STDIN_FILENO;
    sh_jobs_init(jobs, terminal);
    state->jobs = jobs;
    jobs->notify_now = sh_option_on(state, SH_NOTIFY);
    if (sh_option_on(state, SH_MONITOR))
        sh_jobs_set_control(jobs, true);
    if (jobs->control)
        state->options |= SH_MONITOR;
}

static void start_interactive(struct sh_state *state)
{
    struct sigaction interrupt = {.sa_handler = sh_editor_interrupt};
    struct sigaction quit = {.sa_handler = SIG_IGN};

    sigemptyset(&interrupt.sa_mask);
    sigemptyset(&quit.sa_mask);
    sigaction(SIGINT, &interrupt, NULL);
    sigaction(SIGQUIT, &quit, NULL);
    sh_startup_file(state);
    state->jump = SH_JUMP_NONE;
    if (state->reads_input) {
        sh_history_init(state);
        sh_editor_init();
        sh_completion_install(state);
    }
}

static bool run_commands(struct sh_state *state, const struct commands *commands)
{
    if (commands->text) {
        sh_eval_text(state, commands->text);
        return true;
    }
    if (!isatty(STDIN_FILENO) && setvbuf(stdin, NULL, _IONBF, 0) != 0) {
        fputs("42sh: could not configure stdin\n", stderr);
        return false;
    }
    sh_eval_stream(state, stdin);
    return true;
}

static int end_shell(struct sh_state *state, struct sh_jobs *jobs)
{
    int status = sh_trap_run_exit(state, state->last_status);

    if (state->interactive) {
        sh_history_save();
        sh_history_destroy();
    }
    sh_jobs_reap(jobs);
    sh_jobs_destroy(jobs);
    sh_function_destroy();
    sh_trap_destroy();
    sh_alias_destroy();
    sh_hash_destroy();
    return status;
}

int main(int argc, char **argv, char **envp)
{
    struct sh_state state;
    struct sh_jobs jobs;
    struct commands commands = {0};
    int status;

    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        puts("42sh (development)");
        return 0;
    }
    if (!sh_state_init(&state, envp)) {
        fputs("42sh: cannot initialize variables\n", stderr);
        return 1;
    }
    state.jobs = NULL;
    status = read_arguments(&state, argv, &commands);
    if (status != 0) {
        sh_state_destroy(&state);
        return status;
    }
    if (!sh_init_pwd(&state) || !sh_startup_variables(&state)) {
        fputs("42sh: cannot initialize variables\n", stderr);
        sh_state_destroy(&state);
        free(commands.script);
        return 1;
    }
    sh_trap_set_shell(&state);
    start_jobs(&state, &jobs);
    if (state.interactive)
        start_interactive(&state);
    if (run_commands(&state, &commands)) {
        status = end_shell(&state, &jobs);
    } else {
        sh_jobs_destroy(&jobs);
        status = 1;
    }
    free(commands.script);
    sh_state_destroy(&state);
    return status;
}
