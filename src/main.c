#include "shell.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static enum sh_parse_result process(struct sh_state *state, const char *source,
                                    size_t *error)
{
    struct sh_tokens tokens = {0};
    struct sh_node *root = NULL;
    enum sh_parse_result result = sh_lex(source, &tokens, error);

    if (result == SH_PARSE_OK)
        result = sh_parse(&tokens, &root, error);
    if (result == SH_PARSE_OK)
        sh_execute(state, root);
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

static void stream(struct sh_state *state)
{
    char *line = NULL;
    size_t capacity = 0;
    char *source = NULL;
    size_t used = 0;
    size_t error = 0;
    enum sh_parse_result result = SH_PARSE_OK;

    while (!state->exit_requested) {
        ssize_t len;

        if (state->interactive) {
            fputs(used ? "> " : "42sh$ ", stderr);
            fflush(stderr);
        }
        len = getline(&line, &capacity, stdin);
        if (len < 0)
            break;
        if (!append_input(&source, &used, line, (size_t)len)) {
            result = SH_PARSE_NOMEM;
            break;
        }
        result = process(state, source, &error);
        if (result != SH_PARSE_INCOMPLETE) {
            report(state, result, error);
            used = 0;
            if (!state->interactive && result != SH_PARSE_OK)
                break;
        }
    }
    if (used && result != SH_PARSE_OK)
        report(state, result, error);
    if (ferror(stdin)) {
        perror("42sh: stdin");
        state->last_status = 1;
    }
    free(source);
    free(line);
}

int main(int argc, char **argv, char **envp)
{
    struct sh_state state;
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
    if (argc == 3) {
        size_t error = 0;
        enum sh_parse_result result = process(&state, argv[2], &error);
        report(&state, result, error);
    } else {
        state.interactive = isatty(STDIN_FILENO);
        if (setvbuf(stdin, NULL, _IONBF, 0) != 0) {
            fputs("42sh: could not configure stdin\n", stderr);
            sh_state_destroy(&state);
            return 1;
        }
        stream(&state);
    }
    status = state.last_status;
    sh_state_destroy(&state);
    return status;
}
