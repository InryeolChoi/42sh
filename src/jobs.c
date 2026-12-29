#include "jobs.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/* The first two are only restored in children; the shell sets its own. */
static const int job_signals[SH_JOBS_SIGNALS] = {
    SIGINT, SIGQUIT, SIGTSTP, SIGTTIN, SIGTTOU
};
#define FIRST_IGNORED 2

/* Attempts to be moved to the foreground; an orphaned group never stops. */
#define FOREGROUND_TRIES 16

static void set_signal(int signal, void (*handler)(int))
{
    struct sigaction action = {.sa_handler = handler};

    sigemptyset(&action.sa_mask);
    sigaction(signal, &action, NULL);
}

static void restore_signals(const struct sh_jobs *jobs)
{
    for (size_t i = 0; i < SH_JOBS_SIGNALS; i++)
        sigaction(job_signals[i], &jobs->original[i], NULL);
}

static bool set_foreground(int terminal, pid_t pgid)
{
    int result;

    do {
        result = tcsetpgrp(terminal, pgid);
    } while (result < 0 && errno == EINTR);
    return result == 0;
}

static bool get_modes(int terminal, struct termios *modes)
{
    int result;

    do {
        result = tcgetattr(terminal, modes);
    } while (result < 0 && errno == EINTR);
    return result == 0;
}

static void set_modes(int terminal, const struct termios *modes)
{
    int result;

    do {
        result = tcsetattr(terminal, TCSADRAIN, modes);
    } while (result < 0 && errno == EINTR);
}

/* A shell started in the background stops here until it is resumed. */
static bool await_foreground(int terminal)
{
    set_signal(SIGTTIN, SIG_DFL);
    for (int i = 0; i < FOREGROUND_TRIES; i++) {
        pid_t owner = tcgetpgrp(terminal);

        if (owner < 0)
            return false;
        if (owner == getpgrp())
            return true;
        kill(0, SIGTTIN);
    }
    return false;
}

static bool enable_control(struct sh_jobs *jobs, int terminal)
{
    /* High, so that it is unlikely to meet a user's descriptor. */
    jobs->terminal = fcntl(terminal, F_DUPFD_CLOEXEC, 100);
    if (jobs->terminal < 0)
        jobs->terminal = fcntl(terminal, F_DUPFD_CLOEXEC, 10);
    if (jobs->terminal < 0)
        return false;
    if (!await_foreground(jobs->terminal))
        return false;
    jobs->original_pgid = getpgrp();
    for (size_t i = FIRST_IGNORED; i < SH_JOBS_SIGNALS; i++)
        set_signal(job_signals[i], SIG_IGN);
    /* A session leader cannot do this, but already leads its group. */
    if (jobs->original_pgid != getpid() && setpgid(0, 0) < 0)
        return false;
    jobs->shell_pgid = getpgrp();
    if (set_foreground(jobs->terminal, jobs->shell_pgid))
        return true;
    if (jobs->original_pgid != jobs->shell_pgid)
        setpgid(0, jobs->original_pgid);
    return false;
}

bool sh_jobs_init(struct sh_jobs *jobs, int terminal)
{
    *jobs = (struct sh_jobs){.terminal = -1};
    if (terminal < 0)
        return true;
    for (size_t i = 0; i < SH_JOBS_SIGNALS; i++)
        sigaction(job_signals[i], NULL, &jobs->original[i]);
    jobs->control = enable_control(jobs, terminal);
    if (!jobs->control) {
        restore_signals(jobs);
        if (jobs->terminal >= 0)
            close(jobs->terminal);
        jobs->terminal = -1;
    }
    return jobs->control;
}

static void free_job(struct sh_job *job)
{
    free(job->command);
    free(job);
}

void sh_jobs_destroy(struct sh_jobs *jobs)
{
    while (jobs->completed) {
        struct sh_completed *next = jobs->completed->next;

        free(jobs->completed);
        jobs->completed = next;
    }
    while (jobs->first) {
        struct sh_job *next = jobs->first->next;

        free_job(jobs->first);
        jobs->first = next;
    }
    if (jobs->control) {
        /* While SIGTTOU is still ignored: this may put us in the background. */
        if (jobs->original_pgid != jobs->shell_pgid) {
            set_foreground(jobs->terminal, jobs->original_pgid);
            setpgid(0, jobs->original_pgid);
        }
        restore_signals(jobs);
    }
    if (jobs->terminal >= 0)
        close(jobs->terminal);
    *jobs = (struct sh_jobs){.terminal = -1};
}

struct sh_job *sh_job_new(struct sh_jobs *jobs, const char *command,
    size_t capacity)
{
    struct sh_job **link = &jobs->first;
    struct sh_job *job;
    int id = 1;

    for (; *link; link = &(*link)->next) {
        if ((*link)->id == INT_MAX)
            return NULL;
        id = (*link)->id + 1;
    }
    if (capacity > (SIZE_MAX - sizeof *job) / sizeof *job->processes)
        return NULL;
    job = calloc(1, sizeof *job + capacity * sizeof *job->processes);
    if (!job)
        return NULL;
    job->command = strdup(command);
    if (!job->command) {
        free(job);
        return NULL;
    }
    job->id = id;
    job->capacity = capacity;
    job->grouped = jobs->control;
    *link = job;
    /* Before fork, because a child may change the modes at once. */
    if (jobs->control)
        jobs->has_modes = get_modes(jobs->terminal, &jobs->modes);
    return job;
}

bool sh_job_add(struct sh_job *job, pid_t pid)
{
    if (job->count == job->capacity)
        return false;
    if (job->pgid == 0)
        job->pgid = pid;
    /* The child does the same. Whichever is late fails harmlessly. */
    if (job->grouped)
        setpgid(pid, job->pgid);
    job->processes[job->count++].pid = pid;
    return true;
}

void sh_jobs_child(struct sh_jobs *jobs, const struct sh_job *job,
    bool foreground)
{
    if (jobs->control) {
        pid_t pgid = job->pgid ? job->pgid : getpid();

        setpgid(0, pgid);
        /* The parent does this too, but maybe only after we need it. */
        if (foreground)
            set_foreground(jobs->terminal, pgid);
        restore_signals(jobs);
    } else if (!foreground) {
        /* The job shares the shell's group, so the keyboard must not hit it. */
        set_signal(SIGINT, SIG_IGN);
        set_signal(SIGQUIT, SIG_IGN);
    }
    jobs->control = false;
    jobs->child = true;
}

void sh_job_discard(struct sh_jobs *jobs, struct sh_job *job)
{
    struct sh_job **link = &jobs->first;

    while (*link && *link != job)
        link = &(*link)->next;
    if (!*link)
        return;
    *link = job->next;
    free_job(job);
}

enum sh_job_state sh_job_state(const struct sh_job *job)
{
    enum sh_job_state state = SH_JOB_DONE;

    for (size_t i = 0; i < job->count; i++) {
        if (job->processes[i].state == SH_JOB_RUNNING)
            return SH_JOB_RUNNING;
        if (job->processes[i].state == SH_JOB_STOPPED)
            state = SH_JOB_STOPPED;
    }
    return state;
}

/* The process whose status stands for the job, or null if it has none. */
static const struct sh_process *deciding(const struct sh_job *job)
{
    enum sh_job_state state = sh_job_state(job);

    for (size_t i = job->count; i-- > 0;) {
        if (job->processes[i].state == state)
            return &job->processes[i];
    }
    return NULL;
}

int sh_job_status(const struct sh_job *job)
{
    const struct sh_process *process = deciding(job);

    if (!process || process->state == SH_JOB_RUNNING)
        return 0;
    if (process->lost)
        return 127;
    if (process->state == SH_JOB_STOPPED)
        return 128 + WSTOPSIG(process->status);
    if (WIFSIGNALED(process->status))
        return 128 + WTERMSIG(process->status);
    return WEXITSTATUS(process->status);
}

static void set_state(struct sh_jobs *jobs, struct sh_job *job,
    struct sh_process *process, enum sh_job_state state, int status)
{
    enum sh_job_state before = sh_job_state(job);
    enum sh_job_state after;

    process->state = state;
    process->status = status;
    after = sh_job_state(job);
    if (after == before)
        return;
    job->changed = after != SH_JOB_RUNNING;
    if (after == SH_JOB_STOPPED)
        job->recency = ++jobs->recency;
}

static void remember_completed(struct sh_jobs *jobs, pid_t pid, int status)
{
    struct sh_completed **link = &jobs->completed;
    struct sh_completed *completed;

    while (*link) {
        if ((*link)->pid == pid) {
            (*link)->status = status;
            (*link)->collected = false;
            return;
        }
        link = &(*link)->next;
    }
    completed = malloc(sizeof *completed);
    if (!completed)
        return;
    completed->next = jobs->completed;
    completed->pid = pid;
    completed->status = status;
    completed->collected = false;
    jobs->completed = completed;
}

static void record(struct sh_jobs *jobs, struct sh_job *job,
    struct sh_process *process, int status)
{
    /* First: some systems encode a continue as a kind of stop. */
    if (WIFCONTINUED(status))
        set_state(jobs, job, process, SH_JOB_RUNNING, 0);
    else if (WIFSTOPPED(status))
        set_state(jobs, job, process, SH_JOB_STOPPED, status);
    else {
        set_state(jobs, job, process, SH_JOB_DONE, status);
        remember_completed(jobs, process->pid, status);
    }
}

bool sh_jobs_record(struct sh_jobs *jobs, pid_t pid, int status)
{
    for (struct sh_job *job = jobs->first; job; job = job->next) {
        for (size_t i = 0; i < job->count; i++) {
            struct sh_process *process = &job->processes[i];

            /* The pid of a finished process may have been reused. */
            if (process->pid == pid && process->state != SH_JOB_DONE) {
                record(jobs, job, process, status);
                return true;
            }
        }
    }
    return false;
}

bool sh_jobs_take_completed(struct sh_jobs *jobs, pid_t pid, int *status)
{
    struct sh_completed **link = &jobs->completed;

    while (*link) {
        struct sh_completed *completed = *link;

        if (completed->pid == pid && !completed->collected) {
            *status = completed->status;
            completed->collected = true;
            return true;
        }
        link = &completed->next;
    }
    return false;
}

static void discard_completed(struct sh_jobs *jobs, pid_t pid)
{
    struct sh_completed **link = &jobs->completed;

    while (*link) {
        struct sh_completed *completed = *link;

        if (completed->pid == pid) {
            *link = completed->next;
            free(completed);
            return;
        }
        link = &completed->next;
    }
}

static struct sh_process *find_process(struct sh_jobs *jobs, pid_t pid,
    struct sh_job **owner)
{
    for (struct sh_job *job = jobs->first; job; job = job->next) {
        for (size_t i = 0; i < job->count; i++) {
            if (job->processes[i].pid == pid) {
                *owner = job;
                return &job->processes[i];
            }
        }
    }
    return NULL;
}

/* Wait for one change of one process. False if there was none to collect. */
static bool wait_process(struct sh_jobs *jobs, struct sh_job *job,
    struct sh_process *process, int options)
{
    int status;
    pid_t pid;

    do {
        pid = waitpid(process->pid, &status, options);
    } while (pid < 0 && errno == EINTR);
    if (pid == 0)
        return false;
    if (pid < 0) {
        process->lost = true;
        set_state(jobs, job, process, SH_JOB_DONE, 0);
    } else {
        record(jobs, job, process, status);
    }
    return true;
}

static void reap_job(struct sh_jobs *jobs, struct sh_job *job)
{
    for (size_t i = 0; i < job->count; i++) {
        while (job->processes[i].state != SH_JOB_DONE
            && wait_process(jobs, job, &job->processes[i],
                WNOHANG | WUNTRACED | WCONTINUED))
            continue;
    }
}

void sh_jobs_reap(struct sh_jobs *jobs)
{
    if (jobs->child)
        return;
    for (struct sh_job *job = jobs->first; job; job = job->next)
        reap_job(jobs, job);
}

bool sh_jobs_have_stopped(const struct sh_jobs *jobs)
{
    for (const struct sh_job *job = jobs->first; job; job = job->next) {
        if (sh_job_state(job) == SH_JOB_STOPPED)
            return true;
    }
    return false;
}

bool sh_jobs_have_running(const struct sh_jobs *jobs)
{
    for (const struct sh_job *job = jobs->first; job; job = job->next) {
        if (sh_job_state(job) == SH_JOB_RUNNING)
            return true;
    }
    return false;
}

static int wait_status(int status)
{
    if (WIFSIGNALED(status))
        return 128 + WTERMSIG(status);
    return WEXITSTATUS(status);
}

int sh_jobs_wait_pid(struct sh_jobs *jobs, pid_t pid)
{
    struct sh_job *owner = NULL;
    struct sh_process *process = find_process(jobs, pid, &owner);
    int status;

    if (!process) {
        if (sh_jobs_take_completed(jobs, pid, &status))
            return wait_status(status);
        return 127;
    }
    if (process->state == SH_JOB_STOPPED)
        return 128 + WSTOPSIG(process->status);
    if (process->state == SH_JOB_DONE) {
        if (sh_jobs_take_completed(jobs, pid, &status))
            return wait_status(status);
        return 127;
    }
    for (;;) {
        pid_t result = waitpid(pid, &status, 0);

        if (result == pid) {
            record(jobs, owner, process, status);
            discard_completed(jobs, pid);
            return wait_status(status);
        }
        if (result < 0 && errno == EINTR)
            return -1;
        if (result < 0 && errno == ECHILD) {
            process->lost = true;
            set_state(jobs, owner, process, SH_JOB_DONE, 0);
            return 127;
        }
        if (result == 0)
            return 0;
    }
}

int sh_jobs_wait_job(struct sh_jobs *jobs, struct sh_job *job)
{
    const struct sh_process *process;

    for (size_t i = 0; i < job->count; i++) {
        struct sh_process *process = &job->processes[i];

        if (process->state == SH_JOB_STOPPED)
            continue;
        if (process->state == SH_JOB_DONE)
            continue;
        for (;;) {
            int raw;

            if (waitpid(process->pid, &raw, 0) == process->pid) {
                record(jobs, job, process, raw);
                break;
            }
            if (errno == EINTR)
                return -1;
            if (errno == ECHILD) {
                process->lost = true;
                set_state(jobs, job, process, SH_JOB_DONE, 0);
                break;
            }
        }
    }
    process = deciding(job);
    if (!process)
        return 127;
    if (process->state == SH_JOB_STOPPED)
        return 128 + WSTOPSIG(process->status);
    if (process->lost)
        return 127;
    discard_completed(jobs, process->pid);
    if (WIFSIGNALED(process->status))
        return 128 + WTERMSIG(process->status);
    return WEXITSTATUS(process->status);
}

int sh_jobs_wait_all(struct sh_jobs *jobs)
{
    for (struct sh_job *job = jobs->first; job; job = job->next) {
        if (sh_job_state(job) == SH_JOB_STOPPED)
            continue;
        if (sh_jobs_wait_job(jobs, job) < 0)
            return -1;
    }
    return 0;
}

int sh_job_signal(const struct sh_job *job, int signal)
{
    int result = -1;

    errno = ESRCH;
    for (size_t i = 0; i < job->count; i++) {
        /* An unreaped member keeps both its pid and the group id reserved. */
        if (job->processes[i].state == SH_JOB_DONE)
            continue;
        if (job->grouped)
            return kill(-job->pgid, signal);
        if (kill(job->processes[i].pid, signal) == 0)
            result = 0;
    }
    return result;
}

static int job_error(const char *reason)
{
    fprintf(stderr, "42sh: %s\n", reason);
    return 1;
}

static bool can_resume(const struct sh_jobs *jobs, const struct sh_job *job)
{
    return jobs->control && job->grouped;
}

static int continue_job(struct sh_jobs *jobs, struct sh_job *job)
{
    /* Before the signal, so that a new stop is not overwritten. */
    for (size_t i = 0; i < job->count; i++) {
        if (job->processes[i].state == SH_JOB_STOPPED)
            set_state(jobs, job, &job->processes[i], SH_JOB_RUNNING, 0);
    }
    return sh_job_signal(job, SIGCONT);
}

static void reclaim_terminal(struct sh_jobs *jobs, struct sh_job *job)
{
    if (sh_job_state(job) == SH_JOB_STOPPED)
        job->has_modes = get_modes(jobs->terminal, &job->modes);
    if (!set_foreground(jobs->terminal, jobs->shell_pgid))
        perror("42sh: cannot reclaim the terminal");
    if (jobs->has_modes)
        set_modes(jobs->terminal, &jobs->modes);
}

/* Finish the line a ^C or ^Z was echoed on, or name another fatal signal. */
static void describe_interruption(const struct sh_job *job)
{
    const struct sh_process *process = deciding(job);

    if (!process || process->lost)
        return;
    if (process->state == SH_JOB_STOPPED
        || (WIFSIGNALED(process->status) && WTERMSIG(process->status) == SIGINT))
        fputc('\n', stderr);
    else if (WIFSIGNALED(process->status)
        && WTERMSIG(process->status) != SIGPIPE)
        fprintf(stderr, "%s\n", strsignal(WTERMSIG(process->status)));
}

int sh_job_foreground(struct sh_jobs *jobs, struct sh_job *job, bool resume)
{
    int options = job->grouped ? WUNTRACED : 0;
    int status;

    if (jobs->child || (resume && !can_resume(jobs, job)))
        return job_error("no job control");
    if (resume) {
        reap_job(jobs, job);
        jobs->has_modes = get_modes(jobs->terminal, &jobs->modes);
    }
    if (job->grouped && sh_job_state(job) != SH_JOB_DONE) {
        /* Fails if the job has just exited; the wait below settles it. */
        set_foreground(jobs->terminal, job->pgid);
        if (resume) {
            if (job->has_modes)
                set_modes(jobs->terminal, &job->modes);
            continue_job(jobs, job);
        }
    }
    /*
     * One process at a time is enough: the job stops or ends only when none
     * of them is running.
     */
    for (size_t i = 0; i < job->count; i++) {
        while (job->processes[i].state == SH_JOB_RUNNING
            || (!job->grouped && job->processes[i].state != SH_JOB_DONE))
            wait_process(jobs, job, &job->processes[i], options);
    }
    if (job->grouped) {
        reclaim_terminal(jobs, job);
        describe_interruption(job);
    }
    status = sh_job_status(job);
    if (sh_job_state(job) == SH_JOB_DONE)
        sh_job_discard(jobs, job);
    return status;
}

int sh_job_background(struct sh_jobs *jobs, struct sh_job *job, bool resume)
{
    if (jobs->child || (resume && !can_resume(jobs, job)))
        return job_error("no job control");
    if (resume) {
        reap_job(jobs, job);
        if (sh_job_state(job) == SH_JOB_DONE)
            return job_error("job has terminated");
        if (continue_job(jobs, job) < 0) {
            perror("42sh: cannot continue job");
            return 1;
        }
    }
    job->recency = ++jobs->recency;
    return 0;
}

/* Does a come before b as the default job? Stopped, then running, then done. */
static bool preferred(const struct sh_job *a, const struct sh_job *b)
{
    static const int rank[] = {
        [SH_JOB_STOPPED] = 2, [SH_JOB_RUNNING] = 1, [SH_JOB_DONE] = 0
    };
    int rank_a = rank[sh_job_state(a)];
    int rank_b = rank[sh_job_state(b)];

    return rank_a != rank_b ? rank_a > rank_b : a->recency > b->recency;
}

static void default_jobs(const struct sh_jobs *jobs, struct sh_job **current,
    struct sh_job **previous)
{
    *current = NULL;
    *previous = NULL;
    for (struct sh_job *job = jobs->first; job; job = job->next) {
        if (job->count == 0)
            continue;
        if (!*current || preferred(job, *current)) {
            *previous = *current;
            *current = job;
        } else if (!*previous || preferred(job, *previous)) {
            *previous = job;
        }
    }
}

static const char *stop_name(int signal)
{
    if (signal == SIGTSTP)
        return "Stopped (SIGTSTP)";
    if (signal == SIGSTOP)
        return "Stopped (SIGSTOP)";
    if (signal == SIGTTIN)
        return "Stopped (SIGTTIN)";
    if (signal == SIGTTOU)
        return "Stopped (SIGTTOU)";
    return "Stopped";
}

static void print_state(const struct sh_job *job, FILE *output)
{
    const struct sh_process *process = deciding(job);

    if (!process || process->state == SH_JOB_RUNNING)
        fputs("Running", output);
    else if (process->state == SH_JOB_STOPPED)
        fputs(stop_name(WSTOPSIG(process->status)), output);
    else if (!process->lost && WIFSIGNALED(process->status))
        fputs(strsignal(WTERMSIG(process->status)), output);
    else if (sh_job_status(job) != 0)
        fprintf(output, "Done(%d)", sh_job_status(job));
    else
        fputs("Done", output);
}

/* The layout is the one POSIX gives for jobs. */
static void print_job(const struct sh_job *job, char marker,
    enum sh_job_format format, FILE *output)
{
    if (format == SH_JOB_PGID) {
        fprintf(output, "%ld\n", (long)job->pgid);
        return;
    }
    fprintf(output, "[%d] %c ", job->id, marker);
    if (format == SH_JOB_LONG)
        fprintf(output, "%ld ", (long)job->pgid);
    print_state(job, output);
    fprintf(output, " %s\n", job->command);
}

static void report_jobs(struct sh_jobs *jobs, const struct sh_job *only,
    bool changed_only, enum sh_job_format format, FILE *output)
{
    struct sh_job *current;
    struct sh_job *previous;
    struct sh_job *next;

    /* Fixed first, so that freeing jobs does not move the markers. */
    default_jobs(jobs, &current, &previous);
    for (struct sh_job *job = jobs->first; job; job = next) {
        char marker = job == current ? '+' : job == previous ? '-' : ' ';

        next = job->next;
        if (job->count == 0 || (only && job != only)
            || (changed_only && !job->changed))
            continue;
        if (output)
            print_job(job, marker, format, output);
        job->changed = false;
        if (sh_job_state(job) == SH_JOB_DONE)
            sh_job_discard(jobs, job);
    }
}

void sh_jobs_notify(struct sh_jobs *jobs, FILE *output)
{
    report_jobs(jobs, NULL, true, SH_JOB_SHORT, output);
}

void sh_jobs_print(struct sh_jobs *jobs, struct sh_job *job,
    enum sh_job_format format, FILE *output)
{
    report_jobs(jobs, job, false, format, output);
}

static bool parse_id(const char *text, int *id)
{
    int value = 0;

    if (!*text)
        return false;
    for (; *text; text++) {
        if (*text < '0' || *text > '9' || value > (INT_MAX - (*text - '0')) / 10)
            return false;
        value = value * 10 + (*text - '0');
    }
    *id = value;
    return true;
}

static bool matches(const struct sh_job *job, const char *spec)
{
    int id;

    if (parse_id(spec, &id))
        return job->id == id;
    if (*spec == '?')
        return strstr(job->command, spec + 1) != NULL;
    return strncmp(job->command, spec, strlen(spec)) == 0;
}

enum sh_job_lookup sh_jobs_find(const struct sh_jobs *jobs, const char *spec,
    struct sh_job **job)
{
    struct sh_job *current;
    struct sh_job *previous;

    *job = NULL;
    if (spec && *spec++ != '%')
        return SH_JOB_NONE;
    default_jobs(jobs, &current, &previous);
    if (!spec || !*spec || strcmp(spec, "%") == 0 || strcmp(spec, "+") == 0) {
        *job = current;
    } else if (strcmp(spec, "-") == 0) {
        /* With a single job, it is both. */
        *job = previous ? previous : current;
    } else {
        for (struct sh_job *each = jobs->first; each; each = each->next) {
            if (each->count == 0 || !matches(each, spec))
                continue;
            if (*job) {
                *job = NULL;
                return SH_JOB_AMBIGUOUS;
            }
            *job = each;
        }
    }
    return *job ? SH_JOB_FOUND : SH_JOB_NONE;
}
