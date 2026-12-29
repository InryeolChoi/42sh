#include "shell.h"
#include "alias.h"
#include "completion.h"
#include "compound.h"
#include "heredoc.h"
#include "editor.h"
#include "jobs.h"
#include "options.h"
#include "prompt.h"
#include "sh_history.h"
#include "trap.h"

#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* A terminal that is gone also reads as an end, again and again. */
#define ENDS_IGNORED 10

/* Where the text of here-documents comes from. */
struct text_source {
    FILE *input;
    struct sh_state *state;
    size_t *lines; /* Counts what is read. */
    bool editing;
    bool verbose;
    bool interrupted;
};

static ssize_t read_typed(struct sh_state *state, char **line, size_t *capacity,
                          enum sh_editor_purpose purpose)
{
    char *prompt = sh_prompt(state, purpose == SH_EDITOR_COMMAND ? "PS1" : "PS2");
    ssize_t length = sh_editor_getline(line, capacity, purpose, prompt ? prompt : "",
        state->jobs);

    free(prompt);
    return length;
}

/*
 * What is typed ahead is in the terminal as the line editor wants it, so only that
 * can read it.
 */
static ssize_t read_text(char **line, size_t *capacity, void *context)
{
    struct text_source *source = context;
    ssize_t length;

    if (source->editing)
        length = read_typed(source->state, line, capacity, SH_EDITOR_TEXT);
    else
        length = getline(line, capacity, source->input);
    source->interrupted = source->editing && length == SH_EDITOR_INTERRUPTED;
    *source->lines += length >= 0;
    if (source->verbose && length >= 0)
        fputs(*line, stderr);
    return length;
}

static bool is_verbose(const struct sh_state *state)
{
    return sh_option_on(state, SH_VERBOSE) && !state->echoed;
}

/* source is what was typed after alias expansion. */
static enum sh_parse_result process_text(struct sh_state *state, const char *source,
                                    const char *typed, size_t *error, FILE *input, struct sh_heredocs *docs,
                                    bool editing, size_t *lines, bool *handled)
{
    struct sh_tokens tokens = {0};
    struct sh_node *root = NULL;
    enum sh_parse_result result = sh_lex(source, &tokens, error);

    if (result == SH_PARSE_OK) {
        result = sh_parse(&tokens, &root, error);
        if (result == SH_PARSE_OK || result == SH_PARSE_INCOMPLETE) {
            struct text_source text = {
                .input = input, .state = state, .editing = editing, .lines = lines,
                .verbose = is_verbose(state),
            };
            enum sh_parse_result collected = sh_collect_heredocs(docs, &tokens, read_text,
                                                                 &text);

            if (text.interrupted) {
                sh_heredocs_destroy(docs);
                sh_node_free(root);
                sh_tokens_free(&tokens);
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
    /* One with an error can be corrected; the module skips blank ones. */
    if (editing && (result == SH_PARSE_OK || result == SH_PARSE_SYNTAX))
        sh_history_add(typed);
    if (result == SH_PARSE_OK && root) {
        const char *outer = state->command_line;

        *handled = true;
        state->command_line = source;
        sh_execute(state, root);
        state->command_line = outer;
        /* Whatever it left has come to its end here. */
        if (editing)
            state->jump = SH_JUMP_NONE;
    }
    if (result != SH_PARSE_INCOMPLETE)
        sh_heredocs_destroy(docs);
    sh_node_free(root);
    sh_tokens_free(&tokens);
    return result;
}

static enum sh_parse_result process(struct sh_state *state, const char *typed,
                                    size_t *error, FILE *input, struct sh_heredocs *docs,
                                    bool editing, size_t *lines, bool *handled)
{
    enum sh_parse_result result;
    char *expanded;

    if (!sh_alias_expand(typed, &expanded)) {
        if (errno != E2BIG)
            return SH_PARSE_NOMEM;
        fputs("42sh: alias expansion is too long\n", stderr);
        sh_heredocs_destroy(docs);
        state->last_status = 1;
        *handled = true;
        return SH_PARSE_OK;
    }
    result = process_text(state, expanded ? expanded : typed, typed, error, input, docs,
                          editing, lines, handled);
    free(expanded);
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

char *sh_command_text(const struct sh_state *state)
{
    const char *source = state->command_line;
    size_t begin = state->command_begin;
    size_t end = state->command_end;
    char *text;

    if (!source)
        return NULL;
    if (end > strlen(source))
        end = strlen(source);
    if (begin > end)
        begin = end;
    while (begin < end && (source[begin] == ' ' || source[begin] == '\t'))
        begin++;
    while (end > begin && (source[end - 1] == ' ' || source[end - 1] == '\t'
                          || source[end - 1] == '\n'))
        end--;
    text = malloc(end - begin + 1);
    if (!text)
        return NULL;
    memcpy(text, source + begin, end - begin);
    text[end - begin] = '\0';
    return text;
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

/*
 * Append a line from the terminal after history expansion. Every result but an
 * error leaves the whole command so far in source.
 */
static enum sh_history_result expand_line(struct sh_state *state, char **source,
                                          size_t *used, const char *line)
{
    char *expanded;
    enum sh_history_result result = sh_history_expand(*used ? *source : NULL, line, &expanded);

    if (result != SH_HISTORY_ERROR && !append_input(source, used, expanded, strlen(expanded))) {
        fputs("42sh: out of memory\n", stderr);
        result = SH_HISTORY_ERROR;
    }
    if (result == SH_HISTORY_EXPANDED || result == SH_HISTORY_PRINT_ONLY)
        fputs(expanded, stderr);
    if (result == SH_HISTORY_PRINT_ONLY)
        sh_history_add(*source);
    if (result == SH_HISTORY_ERROR)
        state->last_status = 1;
    free(expanded);
    return result;
}

/* The first line has the given number. Returns whether there were any commands. */
static bool evaluate(struct sh_state *state, FILE *input, size_t first_line,
                     enum sh_parse_result *outcome)
{
    /* An interactive shell also evaluates text that nobody typed, for fc. */
    bool editing = state->interactive && input == stdin;
    char *line = NULL;
    size_t capacity = 0;
    char *source = NULL;
    size_t used = 0;
    size_t error = 0;
    size_t lines = 0;
    unsigned ends = 0;
    struct sh_heredocs docs = {0};
    bool handled = false;
    enum sh_parse_result result = SH_PARSE_OK;

    while (!state->exit_requested && state->jump == SH_JUMP_NONE) {
        ssize_t len;

        if (state->jobs) {
            sh_jobs_reap(state->jobs);
            sh_jobs_notify(state->jobs, state->interactive ? stderr : NULL);
        }
        if (editing) {
            sh_completion_context(used ? source : "");
            len = read_typed(state, &line, &capacity,
                used ? SH_EDITOR_CONTINUATION : SH_EDITOR_COMMAND);
        } else {
            len = getline(&line, &capacity, input);
        }
        if (len == SH_EDITOR_INTERRUPTED) {
            sh_heredocs_destroy(&docs);
            clearerr(input);
            used = 0;
            state->last_status = 130;
            handled = true;
            sh_trap_run(state);
            continue;
        }
        if (len < 0) {
            if (editing && sh_option_on(state, SH_IGNOREEOF) && ends++ < ENDS_IGNORED) {
                fputs("42sh: use \"exit\" to leave the shell\n", stderr);
                handled = true;
                continue;
            }
            if (editing && state->jobs
                && sh_jobs_have_stopped(state->jobs)) {
                if (state->exit_warning) {
                    state->exit_requested = true;
                    break;
                }
                fputs("42sh: there are stopped jobs\n", stderr);
                state->exit_warning = true;
                state->last_status = 1;
                handled = true;
                continue;
            }
            break;
        }
        ends = 0;
        if (!used) {
            state->line = first_line + lines;
            /* What came while the shell waited for the line. */
            sh_trap_run(state);
        }
        lines++;
        if (is_verbose(state))
            fputs(line, stderr);
        if (editing) {
            enum sh_history_result expansion = expand_line(state, &source, &used, line);

            if (expansion == SH_HISTORY_ERROR || expansion == SH_HISTORY_PRINT_ONLY) {
                /* The command is dropped whole. */
                used = 0;
                sh_heredocs_destroy(&docs);
                handled = true;
                continue;
            }
        } else if (!append_input(&source, &used, line, (size_t)len)) {
            result = SH_PARSE_NOMEM;
            break;
        }
        result = process(state, source, &error, input, &docs, editing, &lines, &handled);
        if (result != SH_PARSE_INCOMPLETE) {
            report(state, result, error);
            if (result != SH_PARSE_OK)
                handled = true;
            used = 0;
            /* What is typed ahead is lost at an interrupt, too. */
            if (editing && state->jobs) {
                if (state->jobs->interruption == SIGINT)
                    sh_editor_discard();
                state->jobs->interruption = 0;
            }
            if (!editing && result != SH_PARSE_OK)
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
    if (editing)
        sh_editor_discard();
    sh_heredocs_destroy(&docs);
    free(source);
    free(line);
    *outcome = result;
    return handled;
}

bool sh_eval_stream(struct sh_state *state, FILE *input)
{
    enum sh_parse_result outcome;

    return evaluate(state, input, 1, &outcome);
}

static bool evaluate_text(struct sh_state *state, const char *text, size_t first_line,
                          enum sh_parse_result *outcome)
{
    FILE *commands;
    bool handled;

    *outcome = SH_PARSE_OK;

    if (!*text)
        return false;
    commands = fmemopen((void *)text, strlen(text), "r");
    if (!commands) {
        perror("42sh: command input");
        state->last_status = 1;
        return true;
    }
    handled = evaluate(state, commands, first_line, outcome);
    fclose(commands);
    return handled;
}

bool sh_eval_text(struct sh_state *state, const char *text)
{
    enum sh_parse_result outcome;

    return evaluate_text(state, text, sh_line_number(state), &outcome);
}

bool sh_eval_source(struct sh_state *state, const char *text, size_t first_line, bool echoed)
{
    struct sh_state outer = *state;
    enum sh_parse_result outcome;

    if (!sh_compound_enter(state))
        return true;
    /* This may be all that is left to do here, but its commands are more. */
    state->exec_in_place = false;
    state->echoed = echoed;
    if (!evaluate_text(state, text, first_line, &outcome))
        state->last_status = 0;
    state->exec_in_place = outer.exec_in_place;
    state->command_line = outer.command_line;
    state->command_begin = outer.command_begin;
    state->command_end = outer.command_end;
    state->line = outer.line;
    state->echoed = outer.echoed;
    sh_compound_leave(state);
    return outcome == SH_PARSE_OK;
}
