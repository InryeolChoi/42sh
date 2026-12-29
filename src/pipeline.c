#include "pipeline.h"
#include "jobs.h"
#include "options.h"
#include "redir.h"
#include "trap.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>

static const struct sh_node **stages(const struct sh_node *node, size_t *count)
{
    const struct sh_node *branch = node;
    const struct sh_node **result;
    size_t i;

    *count = 1;
    while (branch->kind == SH_PIPELINE) {
        if (*count >= SIZE_MAX / sizeof(*result))
            return NULL;
        (*count)++;
        branch = branch->left;
    }
    result = malloc(*count * sizeof(*result));
    if (!result)
        return NULL;
    branch = node;
    i = *count;
    while (branch->kind == SH_PIPELINE) {
        result[--i] = branch->right;
        branch = branch->left;
    }
    result[0] = branch;
    return result;
}

static int close_extra(int fd)
{
    if (fd >= 0)
        close(fd);
    return -1;
}

static bool open_pipe(int ends[2])
{
    if (pipe(ends) != 0)
        return false;
    for (size_t i = 0; i < 2; i++) {
        if (ends[i] < 3) {
            int copy = fcntl(ends[i], F_DUPFD_CLOEXEC, 3);

            if (copy < 0) {
                int error = errno;

                close_extra(ends[0]);
                close_extra(ends[1]);
                errno = error;
                return false;
            }
            close_extra(ends[i]);
            ends[i] = copy;
        }
    }
    return true;
}

static bool connect_input(int input, bool use_null)
{
    int temporary = -1;

    if (input < 0 && use_null) {
        temporary = open("/dev/null", O_RDONLY);
        if (temporary < 0)
            return false;
        input = temporary;
    }
    if (input >= 0 && input != STDIN_FILENO && dup2(input, STDIN_FILENO) < 0) {
        close_extra(temporary);
        return false;
    }
    if (temporary > STDIN_FILENO)
        close_extra(temporary);
    return true;
}

static bool is_compound(const struct sh_node *node)
{
    switch (node->kind) {
    case SH_SUBSHELL:
    case SH_GROUP:
    case SH_IF:
    case SH_WHILE:
    case SH_UNTIL:
    case SH_FOR:
    case SH_CASE:
        return true;
    default:
        return false;
    }
}

static pid_t start_stage(struct sh_state *state, struct sh_jobs *jobs, struct sh_job *job,
                        const struct sh_node *stage, int input, const int ends[2],
                        bool foreground)
{
    pid_t pid = sh_jobs_fork(jobs, job, foreground);
    bool null_input = !foreground && !jobs->control;
    struct sh_jobs own;
    int status;

    if (pid != 0)
        return pid;
    sh_trap_enter_child(state);
    sh_redir_enter_child();
    /* The stage waits for its own children only, but "jobs | cat" shows those of the shell. */
    if (foreground && stage->kind == SH_COMMAND) {
        sh_jobs_inherit(&own, jobs, job);
    } else {
        sh_jobs_destroy(jobs);
        sh_jobs_init(&own, -1);
    }
    state->jobs = &own;
    if (!connect_input(input, null_input)
        || (ends[1] >= 0 && dup2(ends[1], STDOUT_FILENO) < 0)) {
        perror("42sh: pipeline setup");
        _exit(1);
    }
    close_extra(input);
    close_extra(ends[0]);
    close_extra(ends[1]);
    state->exec_in_place = stage->kind == SH_COMMAND;
    state->runs_in_own_process = is_compound(stage);
    if (stage->kind != SH_COMMAND)
        state->interactive = false;
    status = sh_trap_finish(state, sh_execute(state, stage));
    if (fflush(NULL) == EOF && !status)
        status = 1;
    _exit(status);
}

int sh_run_pipeline(struct sh_state *state, const struct sh_node *node, bool foreground)
{
    struct sh_jobs local;
    struct sh_jobs *jobs = state->jobs;
    const struct sh_node **items;
    struct sh_job *job;
    char *command;
    size_t count;
    int previous = -1;
    int result = 1;

    if (!jobs) {
        sh_jobs_init(&local, -1);
        jobs = &local;
    }
    if (fflush(NULL) == EOF)
        return 1;
    items = stages(node, &count);
    if (!items)
        return 1;
    /* A stage can show what has ended by now. */
    if (jobs->first)
        sh_jobs_reap(jobs);
    command = sh_command_text(state);
    job = sh_job_new(jobs, command ? command : "pipeline", count);
    free(command);
    if (job)
        job->pipefail = sh_option_on(state, SH_PIPEFAIL);
    if (!foreground && job)
        sh_job_remember_status(job);
    if (!job) {
        free(items);
        return 1;
    }
    for (size_t i = 0; i < count; i++) {
        int ends[2] = {-1, -1};
        pid_t pid;

        if (i + 1 < count && !open_pipe(ends)) {
            perror("42sh: pipe");
            break;
        }
        pid = start_stage(state, jobs, job, items[i], previous, ends, foreground);
        previous = close_extra(previous);
        close_extra(ends[1]);
        if (pid < 0) {
            perror("42sh: fork");
            close_extra(ends[0]);
            break;
        }
        sh_job_add(job, pid);
        if (!foreground)
            state->last_pid = pid;
        previous = ends[0];
    }
    close_extra(previous);
    free(items);
    if (job->count != count) {
        if (job->count) {
            sh_job_signal(job, SIGKILL);
            sh_job_foreground(jobs, job, false);
        } else {
            sh_job_discard(jobs, job);
        }
    } else if (foreground) {
        result = sh_job_foreground(jobs, job, false);
    } else {
        if (state->interactive)
            fprintf(stderr, "[%d] %ld\n", job->id, (long)job->pgid);
        result = sh_job_background(jobs, job, false);
    }
    if (!state->jobs)
        sh_jobs_destroy(&local);
    return result;
}
