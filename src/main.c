#include "shell.h"
#include "builtins.h"
#include "alias.h"
#include "completion.h"
#include "editor.h"
#include "function.h"
#include "hash.h"
#include "jobs.h"
#include "sh_history.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define NOT_FOUND 127
#define NOT_RUNNABLE 126

/*
 * The whole text of a script, so that no descriptor is open while it runs. Null
 * after a diagnostic, with the exit status in *status.
 */
static char *read_script(const char *path, int *status)
{
    FILE *file = fopen(path, "r");
    size_t used = 0;
    size_t capacity = 4096;
    char *text = malloc(capacity);
    const char *problem = NULL;

    *status = NOT_RUNNABLE;
    if (!file) {
        problem = strerror(errno);
        *status = errno == ENOENT ? NOT_FOUND : NOT_RUNNABLE;
    }
    errno = 0;
    while (text && !problem) {
        size_t length = fread(text + used, 1, capacity - used - 1, file);
        char *grown;

        used += length;
        if (length == 0) {
            if (ferror(file))
                problem = strerror(errno);
            break;
        }
        if (capacity - used > 1)
            continue;
        capacity *= 2;
        grown = realloc(text, capacity);
        if (!grown)
            free(text);
        text = grown;
    }
    if (file)
        fclose(file);
    if (!text)
        problem = "out of memory";
    else if (!problem && memchr(text, '\0', used))
        problem = "cannot execute binary file";
    if (problem) {
        fprintf(stderr, "42sh: %s: %s\n", path, problem);
        free(text);
        return NULL;
    }
    text[used] = '\0';
    return text;
}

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
        script = read_script(argv[1], &status);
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
    status = state.last_status;
    if (state.interactive) {
        sh_history_persist();
        sh_history_destroy();
    }
    sh_jobs_reap(&jobs);
    sh_jobs_destroy(&jobs);
    sh_function_destroy();
    sh_alias_destroy();
    sh_hash_destroy();
    sh_state_destroy(&state);
    return status;
}
