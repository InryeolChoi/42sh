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

#define ENDS_IGNORED 10

struct command_reader {
    struct sh_state *state;
    FILE *input;
    bool editing;
    char *line;
    size_t line_capacity;
    char *command;
    size_t command_length;
    size_t first_line;
    size_t lines_read;
    unsigned ends_ignored;
    struct sh_heredocs heredocs;
    enum sh_parse_result result;
    size_t error;
    bool handled;
};

struct heredoc_source {
    struct command_reader *reader;
    bool verbose;
    bool interrupted;
};

static ssize_t read_typed(struct sh_state *state, char **line, size_t *capacity,
                          enum sh_editor_purpose purpose)
{
    char *prompt;
    ssize_t length;

    if (purpose == SH_EDITOR_COMMAND)
        prompt = sh_prompt(state, "PS1");
    else
        prompt = sh_prompt(state, "PS2");
    length = sh_editor_getline(line, capacity, purpose, prompt ? prompt : "", state->jobs);
    free(prompt);
    return length;
}

static bool is_verbose(const struct sh_state *state)
{
    return sh_option_on(state, SH_VERBOSE) && !state->already_echoed;
}

static ssize_t read_heredoc_line(char **line, size_t *capacity, void *context)
{
    struct heredoc_source *source = context;
    struct command_reader *reader = source->reader;
    ssize_t length;

    if (reader->editing)
        length = read_typed(reader->state, line, capacity, SH_EDITOR_TEXT);
    else
        length = getline(line, capacity, reader->input);
    source->interrupted = reader->editing && length == SH_EDITOR_INTERRUPTED;
    reader->lines_read += length >= 0;
    if (source->verbose && length >= 0)
        fputs(*line, stderr);
    return length;
}

static enum sh_parse_result read_heredocs(struct command_reader *reader, const char *source,
    const struct sh_tokens *tokens, bool *interrupted)
{
    struct heredoc_source text = {.reader = reader, .verbose = is_verbose(reader->state)};
    enum sh_parse_result result = sh_collect_heredocs(&reader->heredocs, tokens,
        read_heredoc_line, &text);

    *interrupted = text.interrupted;
    if (result == SH_PARSE_INCOMPLETE && !text.interrupted) {
        fputs("42sh: unexpected end of here-document\n", stderr);
        reader->error = strlen(source);
        return SH_PARSE_SYNTAX;
    }
    return result;
}

static enum sh_parse_result parse_command(struct command_reader *reader, const char *source,
    struct sh_node **root, bool *interrupted)
{
    struct sh_tokens tokens = {0};
    enum sh_parse_result result = sh_lex(source, &tokens, &reader->error);

    if (result != SH_PARSE_OK)
        return result;
    result = sh_parse(&tokens, root, &reader->error);
    if (result == SH_PARSE_OK || result == SH_PARSE_INCOMPLETE) {
        enum sh_parse_result collected = read_heredocs(reader, source, &tokens, interrupted);

        if (collected != SH_PARSE_OK)
            result = collected;
    }
    if (result == SH_PARSE_OK)
        result = sh_attach_heredocs(*root, &reader->heredocs);
    sh_tokens_free(&tokens);
    return result;
}

static void execute_command(struct command_reader *reader, const char *source,
    const struct sh_node *root)
{
    struct sh_state *state = reader->state;
    const char *outer = state->command_line;

    reader->handled = true;
    state->command_line = source;
    sh_execute(state, root);
    state->command_line = outer;
    if (reader->editing)
        state->jump = SH_JUMP_NONE;
}

static enum sh_parse_result parse_and_execute(struct command_reader *reader, const char *source)
{
    struct sh_node *root = NULL;
    bool interrupted = false;
    enum sh_parse_result result = parse_command(reader, source, &root, &interrupted);

    if (interrupted) {
        reader->state->last_status = 130;
        reader->handled = true;
        result = SH_PARSE_OK;
    } else {
        if (reader->editing && (result == SH_PARSE_OK || result == SH_PARSE_SYNTAX))
            sh_history_add(reader->command);
        if (result == SH_PARSE_OK && root)
            execute_command(reader, source, root);
    }
    if (result != SH_PARSE_INCOMPLETE)
        sh_heredocs_destroy(&reader->heredocs);
    sh_node_free(root);
    return result;
}

static enum sh_parse_result expand_aliases_and_execute(struct command_reader *reader)
{
    enum sh_parse_result result;
    char *expanded;

    if (!sh_alias_expand(reader->command, &expanded)) {
        if (errno != E2BIG)
            return SH_PARSE_NOMEM;
        fputs("42sh: alias expansion is too long\n", stderr);
        sh_heredocs_destroy(&reader->heredocs);
        reader->state->last_status = 1;
        reader->handled = true;
        return SH_PARSE_OK;
    }
    if (expanded)
        result = parse_and_execute(reader, expanded);
    else
        result = parse_and_execute(reader, reader->command);
    free(expanded);
    return result;
}

static void report_syntax_error(struct sh_state *state, enum sh_parse_result result, size_t error)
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

static bool append_line(struct command_reader *reader, const char *line, size_t length)
{
    char *memory;

    if (length >= SIZE_MAX - reader->command_length)
        return false;
    memory = realloc(reader->command, reader->command_length + length + 1);
    if (!memory)
        return false;
    memcpy(memory + reader->command_length, line, length);
    reader->command = memory;
    reader->command_length += length;
    reader->command[reader->command_length] = '\0';
    return true;
}

static enum sh_history_result expand_history_and_append(struct command_reader *reader)
{
    const char *before = NULL;
    char *expanded;
    enum sh_history_result result;

    if (reader->command_length > 0)
        before = reader->command;
    result = sh_history_expand(before, reader->line, &expanded);
    if (result != SH_HISTORY_ERROR && !append_line(reader, expanded, strlen(expanded))) {
        fputs("42sh: out of memory\n", stderr);
        result = SH_HISTORY_ERROR;
    }
    if (result == SH_HISTORY_EXPANDED || result == SH_HISTORY_PRINT_ONLY)
        fputs(expanded, stderr);
    if (result == SH_HISTORY_PRINT_ONLY)
        sh_history_add(reader->command);
    if (result == SH_HISTORY_ERROR)
        reader->state->last_status = 1;
    free(expanded);
    return result;
}

static void forget_command(struct command_reader *reader)
{
    sh_heredocs_destroy(&reader->heredocs);
    reader->command_length = 0;
    reader->handled = true;
}

static ssize_t read_command_line(struct command_reader *reader)
{
    struct sh_state *state = reader->state;

    if (!reader->editing)
        return getline(&reader->line, &reader->line_capacity, reader->input);
    if (reader->command_length == 0) {
        sh_completion_context("");
        return read_typed(state, &reader->line, &reader->line_capacity, SH_EDITOR_COMMAND);
    }
    sh_completion_context(reader->command);
    return read_typed(state, &reader->line, &reader->line_capacity, SH_EDITOR_CONTINUATION);
}

static void report_finished_jobs(const struct sh_state *state)
{
    if (!state->jobs)
        return;
    sh_jobs_reap(state->jobs);
    if (state->interactive)
        sh_jobs_notify(state->jobs, stderr);
    else
        sh_jobs_notify(state->jobs, NULL);
}

static bool continues_after_end_of_input(struct command_reader *reader)
{
    struct sh_state *state = reader->state;

    if (!reader->editing)
        return false;
    if (sh_option_on(state, SH_IGNOREEOF) && reader->ends_ignored++ < ENDS_IGNORED) {
        fputs("42sh: use \"exit\" to leave the shell\n", stderr);
        reader->handled = true;
        return true;
    }
    if (!state->jobs || !sh_jobs_have_stopped(state->jobs))
        return false;
    if (state->exit_warning) {
        state->exit_requested = true;
        return false;
    }
    fputs("42sh: there are stopped jobs\n", stderr);
    state->exit_warning = true;
    state->last_status = 1;
    reader->handled = true;
    return true;
}

static void begin_line(struct command_reader *reader)
{
    struct sh_state *state = reader->state;

    reader->ends_ignored = 0;
    if (reader->command_length == 0) {
        state->line = reader->first_line + reader->lines_read;
        sh_trap_run_pending(state);
    }
    reader->lines_read++;
    if (is_verbose(state))
        fputs(reader->line, stderr);
}

static void finish_command(struct command_reader *reader)
{
    struct sh_jobs *jobs = reader->state->jobs;

    report_syntax_error(reader->state, reader->result, reader->error);
    if (reader->result != SH_PARSE_OK)
        reader->handled = true;
    reader->command_length = 0;
    if (reader->editing && jobs) {
        if (jobs->interruption == SIGINT)
            sh_editor_discard();
        jobs->interruption = 0;
    }
}

static bool read_and_execute(struct command_reader *reader)
{
    ssize_t length;

    report_finished_jobs(reader->state);
    length = read_command_line(reader);
    if (length == SH_EDITOR_INTERRUPTED) {
        clearerr(reader->input);
        forget_command(reader);
        reader->state->last_status = 130;
        sh_trap_run_pending(reader->state);
        return true;
    }
    if (length < 0)
        return continues_after_end_of_input(reader);
    begin_line(reader);
    if (reader->editing) {
        enum sh_history_result expansion = expand_history_and_append(reader);

        if (expansion == SH_HISTORY_ERROR || expansion == SH_HISTORY_PRINT_ONLY) {
            forget_command(reader);
            return true;
        }
    } else if (!append_line(reader, reader->line, (size_t)length)) {
        reader->result = SH_PARSE_NOMEM;
        return false;
    }
    reader->result = expand_aliases_and_execute(reader);
    if (reader->result == SH_PARSE_INCOMPLETE)
        return true;
    finish_command(reader);
    return reader->editing || reader->result == SH_PARSE_OK;
}

static bool evaluate_input(struct sh_state *state, FILE *input, size_t first_line,
                           enum sh_parse_result *outcome)
{
    struct command_reader reader = {
        .state = state, .input = input, .first_line = first_line, .result = SH_PARSE_OK,
        .editing = state->interactive && input == stdin,
    };
    bool more = true;

    while (more && !state->exit_requested && state->jump == SH_JUMP_NONE)
        more = read_and_execute(&reader);
    if (reader.command_length > 0 && reader.result != SH_PARSE_OK) {
        report_syntax_error(state, reader.result, reader.error);
        reader.handled = true;
    }
    if (ferror(input)) {
        perror("42sh: stdin");
        state->last_status = 1;
        reader.handled = true;
    }
    if (reader.editing)
        sh_editor_discard();
    sh_heredocs_destroy(&reader.heredocs);
    free(reader.command);
    free(reader.line);
    *outcome = reader.result;
    return reader.handled;
}

bool sh_eval_stream(struct sh_state *state, FILE *input)
{
    enum sh_parse_result outcome;

    return evaluate_input(state, input, 1, &outcome);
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
    handled = evaluate_input(state, commands, first_line, outcome);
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

    if (!sh_nesting_enter(state))
        return true;
    state->exec_in_place = false;
    state->already_echoed = echoed;
    if (!evaluate_text(state, text, first_line, &outcome))
        state->last_status = 0;
    state->exec_in_place = outer.exec_in_place;
    state->command_line = outer.command_line;
    state->command_begin = outer.command_begin;
    state->command_end = outer.command_end;
    state->line = outer.line;
    state->already_echoed = outer.already_echoed;
    sh_nesting_leave(state);
    return outcome == SH_PARSE_OK;
}
