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

static const struct sh_node **collect_stages(const struct sh_node *node, size_t *count)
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

static int close_if_open(int fd)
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

                close_if_open(ends[0]);
                close_if_open(ends[1]);
                errno = error;
                return false;
            }
            close_if_open(ends[i]);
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
        close_if_open(temporary);
        return false;
    }
    if (temporary > STDIN_FILENO)
        close_if_open(temporary);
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

static void wait_until_all_stages_join(const int start_gate[2])
{
    char byte;

    if (start_gate[0] < 0)
        return;
    close(start_gate[1]);
    while (read(start_gate[0], &byte, 1) < 0 && errno == EINTR)
        continue;
    close(start_gate[0]);
}

static pid_t start_stage(struct sh_state *state, struct sh_jobs *jobs, struct sh_job *job,
                        const struct sh_node *stage, int input, const int ends[2],
                        bool foreground, const int start_gate[2],
                        const struct sh_node *const *items)
{
    bool null_input = !foreground && !jobs->control;
    sigset_t before;
    pid_t pid = sh_jobs_fork(jobs, job, foreground, &before);
    struct sh_jobs own;
    int status;

    if (pid != 0)
        return pid;
    sh_trap_reset_in_child(state);
    sigprocmask(SIG_SETMASK, &before, NULL);
    wait_until_all_stages_join(start_gate);
    sh_redir_close_saved_in_child();
    if (foreground && stage->kind == SH_COMMAND) {
        sh_jobs_inherit(&own, jobs, job);
    } else {
        sh_jobs_destroy(jobs);
        sh_jobs_init(&own, -1);
    }
    state->jobs = &own;
    if (!foreground && stage->kind != SH_COMMAND)
        state->background_job = true;
    if (!connect_input(input, null_input)
        || (ends[1] >= 0 && dup2(ends[1], STDOUT_FILENO) < 0)) {
        perror("42sh: pipeline setup");
        free((void *)items);
        _exit(1);
    }
    close_if_open(input);
    close_if_open(ends[0]);
    close_if_open(ends[1]);
    state->exec_in_place = stage->kind == SH_COMMAND;
    state->runs_in_own_process = is_compound(stage);
    if (stage->kind != SH_COMMAND)
        state->interactive = false;
    status = sh_trap_run_exit(state, sh_execute(state, stage));
    if (fflush(NULL) == EOF && !status)
        status = 1;
    free((void *)items);
    _exit(status);
}

static struct sh_job *create_job(const struct sh_state *state, struct sh_jobs *jobs,
                                 size_t count, bool foreground)
{
    char *command = sh_command_text(state);
    struct sh_job *job = sh_job_new(jobs, command ? command : "pipeline", count);

    free(command);
    if (!job)
        return NULL;
    job->pipefail = sh_option_on(state, SH_PIPEFAIL);
    if (!foreground)
        sh_job_remember_status(job);
    return job;
}

static void start_stages(struct sh_state *state, struct sh_jobs *jobs, struct sh_job *job,
                         const struct sh_node *const *items, size_t count, bool foreground)
{
    int previous = -1;
    int start_gate[2] = {-1, -1};

    if (jobs->control && count > 1 && !open_pipe(start_gate)) {
        perror("42sh: pipe");
        return;
    }
    for (size_t i = 0; i < count; i++) {
        int ends[2] = {-1, -1};
        pid_t pid;

        if (i + 1 < count && !open_pipe(ends)) {
            perror("42sh: pipe");
            break;
        }
        pid = start_stage(state, jobs, job, items[i], previous, ends, foreground, start_gate,
            items);
        previous = close_if_open(previous);
        close_if_open(ends[1]);
        if (pid < 0) {
            perror("42sh: fork");
            close_if_open(ends[0]);
            break;
        }
        sh_job_add(job, pid);
        if (!foreground)
            state->last_pid = pid;
        previous = ends[0];
    }
    close_if_open(previous);
    close_if_open(start_gate[0]);
    close_if_open(start_gate[1]);
}

static int finish_pipeline(const struct sh_state *state, struct sh_jobs *jobs, struct sh_job *job,
                           size_t count, bool foreground)
{
    if (job->count == 0) {
        sh_job_discard(jobs, job);
        return 1;
    }
    if (job->count != count) {
        sh_job_signal(job, SIGKILL);
        sh_job_foreground(jobs, job, false);
        return 1;
    }
    if (foreground)
        return sh_job_foreground(jobs, job, false);
    if (state->interactive)
        fprintf(stderr, "[%d] %ld\n", job->id, (long)job->pgid);
    return sh_job_background(jobs, job, false);
}

int sh_run_pipeline(struct sh_state *state, const struct sh_node *node, bool foreground)
{
    struct sh_jobs local;
    struct sh_jobs *jobs = state->jobs;
    const struct sh_node **items;
    struct sh_job *job;
    size_t count;
    int result = 1;

    if (fflush(NULL) == EOF)
        return 1;
    items = collect_stages(node, &count);
    if (!items)
        return 1;
    if (!jobs) {
        sh_jobs_init(&local, -1);
        jobs = &local;
    }
    if (jobs->first)
        sh_jobs_reap(jobs);
    job = create_job(state, jobs, count, foreground);
    if (job) {
        start_stages(state, jobs, job, items, count, foreground);
        result = finish_pipeline(state, jobs, job, count, foreground);
    }
    free(items);
    if (!state->jobs)
        sh_jobs_destroy(&local);
    return result;
}
