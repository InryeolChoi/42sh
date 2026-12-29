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

int main(int argc, char **argv, char **envp)
{
    struct sh_state state;
    struct sh_start start = {0};
    struct sh_jobs jobs;
    int status = 0;
    size_t used = 0;
    bool ended;
    const char *text = NULL;
    char *script = NULL;

    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        puts("42sh (development)");
        return 0;
    }
    if (!sh_state_init(&state, envp)) {
        fputs("42sh: cannot initialize variables\n", stderr);
        return 1;
    }
    state.jobs = NULL;
    if (argc > 0) {
        state.name = argv[0];
        status = sh_options_take(&state, argv + 1, &used, &ended, &start);
        argv += 1 + used;
    }
    if (status != 0 || (start.command && !*argv)) {
        fputs("usage: 42sh [-+abCefhimnuvx] [-+o option] [script [argument ...]]\n"
              "       42sh [options] -c command [name [argument ...]]\n"
              "       42sh [options] -s [argument ...]\n", stderr);
        sh_state_destroy(&state);
        return 2;
    }
    if (start.command) {
        text = *argv++;
    } else if (*argv && !start.input) {
        script = sh_script_read(*argv, &status);
        if (!script) {
            sh_state_destroy(&state);
            return status;
        }
        text = script;
    }
    state.reads_input = !text;
    if (!start.input && *argv)
        state.name = *argv++;
    state.params.items = argv;
    while (argv[state.params.count])
        state.params.count++;
    state.interactive = start.interactive
        || (!text && isatty(STDIN_FILENO) && isatty(STDERR_FILENO));
    state.started_interactive = state.interactive;
    if (!sh_init_pwd(&state) || !sh_startup_variables(&state)) {
        fputs("42sh: cannot initialize variables\n", stderr);
        sh_state_destroy(&state);
        free(script);
        return 1;
    }
    sh_trap_set_shell(&state);
    sh_jobs_init(&jobs, state.interactive && isatty(STDIN_FILENO) ? STDIN_FILENO : -1);
    state.jobs = &jobs;
    jobs.notify_now = sh_option_on(&state, SH_NOTIFY);
    if (sh_option_on(&state, SH_MONITOR))
        sh_jobs_set_control(&jobs, true);
    if (jobs.control)
        state.options |= SH_MONITOR;
    if (state.interactive) {
        struct sigaction interrupt = {.sa_handler = sh_editor_interrupt};
        struct sigaction quit = {.sa_handler = SIG_IGN};

        sigemptyset(&interrupt.sa_mask);
        sigemptyset(&quit.sa_mask);
        sigaction(SIGINT, &interrupt, NULL);
        sigaction(SIGQUIT, &quit, NULL);
        /* First the file, which can set HISTFILE. */
        sh_startup_file(&state);
        state.jump = SH_JUMP_NONE;
        if (!text) {
            sh_history_init(&state);
            sh_editor_init();
            sh_completion_install(&state);
        }
    }
    if (text) {
        sh_eval_text(&state, text);
        free(script);
    } else {
        if (!isatty(STDIN_FILENO) && setvbuf(stdin, NULL, _IONBF, 0) != 0) {
            fputs("42sh: could not configure stdin\n", stderr);
            sh_jobs_destroy(&jobs);
            sh_state_destroy(&state);
            return 1;
        }
        sh_eval_stream(&state, stdin);
    }
    status = sh_trap_finish(&state, state.last_status);
    if (state.interactive) {
        sh_history_persist();
        sh_history_destroy();
    }
    sh_jobs_reap(&jobs);
    sh_jobs_destroy(&jobs);
    sh_function_destroy();
    sh_trap_destroy();
    sh_alias_destroy();
    sh_hash_destroy();
    sh_state_destroy(&state);
    return status;
}
