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
#include "trap.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv, char **envp)
{
    struct sh_state state;
    struct sh_jobs jobs;
    int status = 0;
    int first = argc;
    const char *text = NULL;
    char *script = NULL;

    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        puts("42sh (development)");
        return 0;
    }
    if (argc > 1 && strcmp(argv[1], "-c") == 0) {
        text = argc > 2 ? argv[2] : NULL;
        first = 3;
    } else if (argc > 1 && argv[1][0] != '-') {
        script = sh_script_read(argv[1], &status);
        if (!script)
            return status;
        text = script;
        first = 1;
    }
    if (argc > 1 && !text) {
        fputs("usage: 42sh [script [argument ...]]\n"
              "       42sh -c command [name [argument ...]]\n", stderr);
        return 2;
    }
    if (!sh_state_init(&state, envp)) {
        fputs("42sh: cannot initialize variables\n", stderr);
        return 1;
    }
    if (!sh_init_pwd(&state)) {
        fputs("42sh: cannot initialize variables\n", stderr);
        sh_state_destroy(&state);
        return 1;
    }
    if (first < argc) {
        state.name = argv[first];
        state.params.items = argv + first + 1;
        state.params.count = (size_t)(argc - first - 1);
    }
    state.interactive = argc == 1 && isatty(STDIN_FILENO);
    sh_jobs_init(&jobs, state.interactive ? STDIN_FILENO : -1);
    state.jobs = &jobs;
    if (jobs.control)
        state.options |= SH_MONITOR;
    if (state.interactive) {
        struct sigaction interrupt = {.sa_handler = sh_editor_interrupt};
        struct sigaction quit = {.sa_handler = SIG_IGN};

        sigemptyset(&interrupt.sa_mask);
        sigemptyset(&quit.sa_mask);
        sigaction(SIGINT, &interrupt, NULL);
        sigaction(SIGQUIT, &quit, NULL);
        sh_history_init(&state);
        sh_editor_init();
        sh_completion_install(&state);
    }
    if (text) {
        sh_eval_text(&state, text);
        free(script);
    } else {
        if (!state.interactive && setvbuf(stdin, NULL, _IONBF, 0) != 0) {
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
