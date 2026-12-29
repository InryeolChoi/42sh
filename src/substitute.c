#include "shell.h"
#include "fatal_signal.h"
#include "jobs.h"
#include "procsub.h"
#include "redir.h"
#include "trap.h"

#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

struct captured {
    char *text;
    size_t used;
    size_t capacity;
};

static bool capture_append(struct captured *output, const char *text, size_t length)
{
    if (length >= SIZE_MAX - output->used)
        return false;
    if (output->used + length + 1 > output->capacity) {
        size_t wanted = output->used + length + 1;
        size_t capacity = wanted <= SIZE_MAX / 2 ? wanted * 2 : wanted;
        char *memory = realloc(output->text, capacity);

        if (!memory)
            return false;
        output->text = memory;
        output->capacity = capacity;
    }
    for (size_t i = 0; i < length; i++) {
        if (text[i] != '\0')
            output->text[output->used++] = text[i];
    }
    output->text[output->used] = '\0';
    return true;
}

static void evaluate_child(struct sh_state state, const char *source, const int pipefd[2],
    const sigset_t *before)
{
    struct sigaction standard = {.sa_handler = SIG_DFL};
    struct sh_jobs jobs;

    close(pipefd[0]);
    if (pipefd[1] != STDOUT_FILENO) {
        if (dup2(pipefd[1], STDOUT_FILENO) < 0)
            _exit(1);
        close(pipefd[1]);
    }
    sh_procsub_keep(&state, source);
    sigemptyset(&standard.sa_mask);
    sigaction(SIGINT, &standard, NULL);
    sigaction(SIGQUIT, &standard, NULL);
    sigprocmask(SIG_SETMASK, before, NULL);
    if (state.interactive)
        sigaction(SIGTERM, &standard, NULL);
    sh_trap_enter_child(&state);
    sh_redir_enter_child();
    sh_jobs_inherit(&jobs, state.jobs, NULL);
    state.jobs = &jobs;
    state.interactive = false;
    state.exec_in_place = false;
    state.exit_requested = false;
    state.echoed = true;
    if (!sh_eval_text(&state, source))
        state.last_status = 0;
    state.last_status = sh_trap_finish(&state, state.last_status);
    if (fflush(NULL) == EOF && state.last_status == 0)
        state.last_status = 1;
    sh_jobs_destroy(&jobs);
    _exit(state.last_status);
}

static char *read_capture(int fd)
{
    struct captured output = {0};
    char chunk[4096];
    ssize_t length;

    do {
        do {
            sh_fatal_signal_wait_begin();
            length = read(fd, chunk, sizeof(chunk));
            sh_fatal_signal_wait_end();
        } while (length < 0 && errno == EINTR);
        if (length < 0 || !capture_append(&output, chunk, (size_t)length)) {
            free(output.text);
            return NULL;
        }
    } while (length);
    while (output.used && output.text[output.used - 1] == '\n')
        output.used--;
    output.text[output.used] = '\0';
    return output.text;
}

char *sh_capture_subshell(const struct sh_state *state, const char *source, int *result)
{
    int pipefd[2];
    sigset_t before;
    pid_t child;
    int status;
    char *output;

    if (fflush(NULL) == EOF || pipe(pipefd) != 0)
        return NULL;
    if (state->jobs && state->jobs->first)
        sh_jobs_reap(state->jobs);
    child = sh_fork(state->interactive || !sh_trap_is_set(SIGINT), &before);
    if (child == 0)
        evaluate_child(*state, source, pipefd, &before);
    close(pipefd[1]);
    if (child < 0) {
        close(pipefd[0]);
        return NULL;
    }
    output = read_capture(pipefd[0]);
    close(pipefd[0]);
    while (waitpid(child, &status, 0) < 0) {
        if (errno != EINTR) {
            free(output);
            return NULL;
        }
    }
    if (result) {
        if (WIFEXITED(status))
            *result = WEXITSTATUS(status);
        else if (WIFSIGNALED(status))
            *result = 128 + WTERMSIG(status);
        else
            *result = 1;
    }
    return output;
}

static char *backtick_source(const char **raw)
{
    const char *scan = *raw + 1;
    char *command = malloc(strlen(scan) + 1);
    size_t length = 0;

    if (!command)
        return NULL;
    while (*scan && *scan != '`') {
        if (*scan == '\\' && scan[1] && strchr("$`\\", scan[1]))
            scan++;
        command[length++] = *scan++;
    }
    if (!*scan) {
        free(command);
        return NULL;
    }
    command[length] = '\0';
    *raw = scan + 1;
    return command;
}

char *sh_capture_expansion(const struct sh_state *state, const char **raw, int *status)
{
    char *command;
    char *output;

    if (**raw == '`') {
        command = backtick_source(raw);
    } else {
        const char *end = sh_substitution_end(*raw);

        if (!end)
            return NULL;
        command = strndup(*raw + 2, (size_t)(end - *raw) - 3);
        *raw = end;
    }
    if (!command)
        return NULL;
    output = sh_capture_subshell(state, command, status);
    free(command);
    return output;
}
