#include "shell.h"
#include "heredoc.h"
#include "editor.h"
#include "jobs.h"

#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static enum sh_parse_result process(struct sh_state *state, const char *source,
                                    size_t *error, FILE *input, struct sh_heredocs *docs)
{
    struct sh_tokens tokens = {0};
    struct sh_node *root = NULL;
    enum sh_parse_result result = sh_lex(source, &tokens, error);

    if (result == SH_PARSE_OK) {
        result = sh_parse(&tokens, &root, error);
        if (result == SH_PARSE_OK || result == SH_PARSE_INCOMPLETE) {
            enum sh_parse_result collected = sh_collect_heredocs(docs, &tokens, input,
                                                                 state->interactive);

            if (collected == SH_PARSE_INCOMPLETE && state->interactive
                && sh_editor_take_interrupt()) {
                sh_heredocs_destroy(docs);
                sh_node_free(root);
                sh_tokens_free(&tokens);
                clearerr(input);
                fputc('\n', stderr);
                state->last_status = 130;
                return SH_PARSE_OK;
            }
            if (collected == SH_PARSE_INCOMPLETE) {
                fputs("42sh: unexpected end of here-document\n", stderr);
                *error = strlen(source);
                result = SH_PARSE_SYNTAX;
            } else if (collected != SH_PARSE_OK) {
                result = collected;
            }
        }
    }
    if (result == SH_PARSE_OK)
        result = sh_attach_heredocs(root, docs);
    if (result == SH_PARSE_OK) {
        state->command_line = source;
        sh_execute(state, root);
        state->command_line = NULL;
    }
    if (result != SH_PARSE_INCOMPLETE)
        sh_heredocs_destroy(docs);
    sh_node_free(root);
    sh_tokens_free(&tokens);
    return result;
}

static void report(struct sh_state *state, enum sh_parse_result result, size_t error)
{
    switch (result) {
    case SH_PARSE_OK:
        break;
    case SH_PARSE_SYNTAX:
        fprintf(stderr, "42sh: syntax error at byte %zu\n", error);
        state->last_status = 2;
        break;
    case SH_PARSE_INCOMPLETE:
        fputs("42sh: unexpected end of input\n", stderr);
        state->last_status = 2;
        break;
    case SH_PARSE_NOMEM:
        fputs("42sh: out of memory\n", stderr);
        state->last_status = 1;
        break;
    }
}

static bool append_input(char **source, size_t *used, const char *line, size_t len)
{
    char *memory;

    if (len >= SIZE_MAX - *used)
        return false;
    memory = realloc(*source, *used + len + 1);
    if (!memory)
        return false;
    memcpy(memory + *used, line, len);
    *used += len;
    memory[*used] = '\0';
    *source = memory;
    return true;
}

static void stream(struct sh_state *state, FILE *input)
{
    char *line = NULL;
    size_t capacity = 0;
    char *source = NULL;
    size_t used = 0;
    size_t error = 0;
    struct sh_heredocs docs = {0};
    enum sh_parse_result result = SH_PARSE_OK;

    while (!state->exit_requested) {
        ssize_t len;

        sh_jobs_reap(state->jobs);
        sh_jobs_notify(state->jobs, state->interactive ? stderr : NULL);
        if (state->interactive)
            len = sh_editor_getline(&line, &capacity, used != 0);
        else
            len = getline(&line, &capacity, input);
        if (len == SH_EDITOR_INTERRUPTED) {
            sh_heredocs_destroy(&docs);
            clearerr(input);
            used = 0;
            state->last_status = 130;
            continue;
        }
        if (len < 0)
            break;
        if (!append_input(&source, &used, line, (size_t)len)) {
            result = SH_PARSE_NOMEM;
            break;
        }
        result = process(state, source, &error, input, &docs);
        if (result != SH_PARSE_INCOMPLETE) {
            report(state, result, error);
            used = 0;
            if (!state->interactive && result != SH_PARSE_OK)
                break;
        }
    }
    if (used && result != SH_PARSE_OK)
        report(state, result, error);
    if (ferror(input)) {
        perror("42sh: stdin");
        state->last_status = 1;
    }
    sh_heredocs_destroy(&docs);
    free(source);
    free(line);
}

int main(int argc, char **argv, char **envp)
{
    struct sh_state state;
    struct sh_jobs jobs;
    int status;

    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        puts("42sh (development)");
        return 0;
    }
    if (argc != 1 && (argc != 3 || strcmp(argv[1], "-c") != 0)) {
        fputs("usage: 42sh [-c command]\n", stderr);
        return 2;
    }
    if (!sh_state_init(&state, envp)) {
        fputs("42sh: cannot initialize variables\n", stderr);
        return 1;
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
    }
    if (argc == 3) {
        FILE *commands = fmemopen(argv[2], strlen(argv[2]), "r");

        if (commands) {
            stream(&state, commands);
            fclose(commands);
        } else if (*argv[2]) {
            perror("42sh: command input");
            state.last_status = 1;
        }
    } else {
        if (!state.interactive && setvbuf(stdin, NULL, _IONBF, 0) != 0) {
            fputs("42sh: could not configure stdin\n", stderr);
            sh_jobs_destroy(&jobs);
            sh_state_destroy(&state);
            return 1;
        }
        stream(&state, stdin);
    }
    status = state.last_status;
    sh_jobs_reap(&jobs);
    sh_jobs_destroy(&jobs);
    sh_state_destroy(&state);
    return status;
}
