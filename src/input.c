#include "shell.h"
#include "heredoc.h"
#include "editor.h"
#include "jobs.h"
#include "sh_history.h"

#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static enum sh_parse_result process(struct sh_state *state, const char *source,
                                    size_t *error, FILE *input, struct sh_heredocs *docs, bool *handled)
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
                *handled = true;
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
    if (result == SH_PARSE_OK && root) {
        *handled = true;
        state->command_line = source;
        if (state->interactive)
            sh_history_add(source);
        sh_execute(state, root);
        state->command_line = NULL;
    } else if (result == SH_PARSE_SYNTAX && state->interactive) {
        sh_history_add(source);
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

bool sh_eval_stream(struct sh_state *state, FILE *input)
{
    char *line = NULL;
    size_t capacity = 0;
    char *source = NULL;
    size_t used = 0;
    size_t error = 0;
    struct sh_heredocs docs = {0};
    bool handled = false;
    enum sh_parse_result result = SH_PARSE_OK;

    while (!state->exit_requested) {
        char *expanded = NULL;
        ssize_t len;

        if (state->jobs) {
            sh_jobs_reap(state->jobs);
            sh_jobs_notify(state->jobs, state->interactive ? stderr : NULL);
        }
        if (state->interactive)
            len = sh_editor_getline(&line, &capacity, used != 0, state->jobs);
        else
            len = getline(&line, &capacity, input);
        if (len == SH_EDITOR_INTERRUPTED) {
            sh_heredocs_destroy(&docs);
            clearerr(input);
            used = 0;
            state->last_status = 130;
            handled = true;
            continue;
        }
        if (len < 0)
            break;
        if (state->interactive && !docs.count) {
            enum sh_history_result expansion =
                sh_history_expand(used ? source : NULL, line, &expanded);

            switch (expansion) {
            case SH_HISTORY_ERROR:
                /* The command is dropped whole. */
                free(expanded);
                sh_heredocs_destroy(&docs);
                used = 0;
                state->last_status = 1;
                handled = true;
                continue;
            case SH_HISTORY_PRINT_ONLY:
                /* The expansion is shown and recorded, but not run. */
                fputs(expanded, stderr);
                sh_history_add(expanded);
                free(expanded);
                sh_heredocs_destroy(&docs);
                used = 0;
                handled = true;
                continue;
            case SH_HISTORY_EXPANDED:
                fputs(expanded, stderr);
                break;
            case SH_HISTORY_UNCHANGED:
                break;
            }
            if (!append_input(&source, &used, expanded, strlen(expanded))) {
                free(expanded);
                result = SH_PARSE_NOMEM;
                break;
            }
            free(expanded);
        } else if (!append_input(&source, &used, line, (size_t)len)) {
            result = SH_PARSE_NOMEM;
            break;
        }
        result = process(state, source, &error, input, &docs, &handled);
        if (result != SH_PARSE_INCOMPLETE) {
            report(state, result, error);
            if (result != SH_PARSE_OK)
                handled = true;
            used = 0;
            if (!state->interactive && result != SH_PARSE_OK)
                break;
        }
    }
    if (used && result != SH_PARSE_OK) {
        report(state, result, error);
        handled = true;
    }
    if (ferror(input)) {
        perror("42sh: stdin");
        state->last_status = 1;
        handled = true;
    }
    sh_heredocs_destroy(&docs);
    free(source);
    free(line);
    return handled;
}


bool sh_eval_text(struct sh_state *state, const char *text)
{
    FILE *commands;
    bool handled;

    if (!*text)
        return false;
    commands = fmemopen((void *)text, strlen(text), "r");
    if (!commands) {
        perror("42sh: command input");
        state->last_status = 1;
        return true;
    }
    handled = sh_eval_stream(state, commands);
    fclose(commands);
    return handled;
}
