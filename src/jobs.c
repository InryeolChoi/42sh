#include "jobs.h"
#include "fatal_signal.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/*
 * The first two are only restored in children; the shell sets its own. SIGTERM is
 * often sent to all processes of a terminal, and must not end the shell there.
 */
static const int job_signals[SH_JOBS_SIGNALS] = {
    SIGINT, SIGQUIT, SIGTSTP, SIGTTIN, SIGTTOU, SIGTERM
};
#define FIRST_IGNORED 2

/* Attempts to be moved to the foreground; an orphaned group never stops. */
#define FOREGROUND_TRIES 16

/* The signal that told a waiting shell to stop, or zero. */
static volatile sig_atomic_t wait_signal;

/* What SIGCHLD did before the watch: it may collect children of its own. Only
   changed while the signal is blocked. */
static void (*child_action)(int);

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

    if (terminal < 0)
        return true;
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
    jobs->own_signals = jobs->control;
    if (!jobs->control) {
        restore_signals(jobs);
        if (jobs->terminal >= 0)
            close(jobs->terminal);
        jobs->terminal = -1;
    }
    return jobs->control;
}

bool sh_jobs_set_control(struct sh_jobs *jobs, bool on)
{
    int terminal;

    if (jobs->child)
        return !on;
    if (!on || jobs->own_signals) {
        jobs->control = on;
        return true;
    }
    for (size_t i = 0; i < SH_JOBS_SIGNALS; i++)
        sigaction(job_signals[i], NULL, &jobs->original[i]);
    jobs->original_pgid = getpgrp();
    jobs->shell_pgid = jobs->original_pgid;
    terminal = open("/dev/tty", O_RDWR | O_CLOEXEC);
    if (terminal >= 0 && tcgetpgrp(terminal) == jobs->shell_pgid) {
        jobs->terminal = fcntl(terminal, F_DUPFD_CLOEXEC, 100);
        if (jobs->terminal < 0)
            jobs->terminal = fcntl(terminal, F_DUPFD_CLOEXEC, 10);
    }
    if (terminal >= 0)
        close(terminal);
    /* To take the terminal back it must not stop the shell. */
    if (jobs->terminal >= 0)
        set_signal(SIGTTOU, SIG_IGN);
    jobs->own_signals = true;
    jobs->control = true;
    return true;
}

static void free_job(struct sh_job *job)
{
    free(job->command);
    free(job);
}

/* How the shell itself handles the signals while it has released them. */
static struct sigaction own_actions[SH_JOBS_SIGNALS];

void sh_jobs_release(struct sh_jobs *jobs)
{
    if (!jobs->own_signals)
        return;
    for (size_t i = 0; i < SH_JOBS_SIGNALS; i++)
        sigaction(job_signals[i], NULL, &own_actions[i]);
    /* While SIGTTOU is still ignored: this may put us in the background. */
    if (jobs->original_pgid != jobs->shell_pgid) {
        set_foreground(jobs->terminal, jobs->original_pgid);
        setpgid(0, jobs->original_pgid);
    }
    restore_signals(jobs);
}

void sh_jobs_retake(struct sh_jobs *jobs)
{
    if (!jobs->own_signals)
        return;
    for (size_t i = 0; i < SH_JOBS_SIGNALS; i++)
        sigaction(job_signals[i], &own_actions[i], NULL);
    if (jobs->original_pgid != jobs->shell_pgid) {
        setpgid(0, jobs->shell_pgid);
        set_foreground(jobs->terminal, jobs->shell_pgid);
    }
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
    sh_jobs_release(jobs);
    if (jobs->terminal >= 0)
        close(jobs->terminal);
    *jobs = (struct sh_jobs){.terminal = -1};
}

void sh_jobs_inherit(struct sh_jobs *jobs, struct sh_jobs *shell, struct sh_job *discard)
{
    struct sh_job *kept = NULL;

    if (shell) {
        if (discard)
            sh_job_discard(shell, discard);
        kept = shell->first ? shell->first : shell->inherited;
        shell->first = NULL;
        shell->inherited = NULL;
        /* Its terminal and signals are not those of a child. */
        shell->control = false;
        shell->own_signals = false;
        sh_jobs_destroy(shell);
    }
    sh_jobs_init(jobs, -1);
    jobs->inherited = kept;
}

struct sh_jobs *sh_jobs_visible(struct sh_jobs *jobs, struct sh_jobs *view)
{
    if (jobs->first || !jobs->inherited)
        return jobs;
    /* It is a child already, so it can wait for none of them. */
    *view = (struct sh_jobs){.first = jobs->inherited, .terminal = -1, .child = true};
    return view;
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

void sh_job_remember_status(struct sh_job *job)
{
    job->remember_status = true;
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
    } else if (jobs->own_signals) {
        /* A job in the group of the shell could not be continued, so none is stopped. */
        sigaction(SIGINT, &jobs->original[0], NULL);
        sigaction(SIGQUIT, &jobs->original[1], NULL);
        sigaction(SIGTERM, &jobs->original[SH_JOBS_SIGNALS - 1], NULL);
    }
    if (!jobs->control && !foreground) {
        /* The job shares the shell's group, so the keyboard must not hit it. */
        set_signal(SIGINT, SIG_IGN);
        set_signal(SIGQUIT, SIG_IGN);
    }
    jobs->control = false;
    /* So that destroying the registry changes neither them nor the terminal. */
    jobs->own_signals = false;
    jobs->child = true;
}

pid_t sh_fork(bool pass, sigset_t *before)
{
    sigset_t signals;
    pid_t pid;
    int error;

    sigemptyset(&signals);
    sigaddset(&signals, SIGINT);
    sigprocmask(SIG_BLOCK, &signals, before);
    pid = fork();
    if (pid == 0)
        return 0;
    error = errno;
    if (pid > 0 && pass && sigpending(&signals) == 0 && sigismember(&signals, SIGINT))
        kill(pid, SIGINT);
    sigprocmask(SIG_SETMASK, before, NULL);
    errno = error;
    return pid;
}

pid_t sh_jobs_fork(struct sh_jobs *jobs, const struct sh_job *job, bool foreground)
{
    struct sigaction action;
    sigset_t before;
    pid_t pid;

    /* In a script with a trap the signal may be meant for the shell alone. */
    sigaction(SIGINT, NULL, &action);
    pid = sh_fork(foreground && (jobs->own_signals || action.sa_handler == SIG_DFL
        || sh_fatal_signal_is_caught(SIGINT)), &before);
    if (pid == 0) {
        /* This also drops one that has come. */
        if (!foreground)
            set_signal(SIGINT, SIG_IGN);
        sh_jobs_child(jobs, job, foreground);
        sigprocmask(SIG_SETMASK, &before, NULL);
    }
    return pid;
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
    const struct sh_process *last = NULL;

    for (size_t i = job->count; i-- > 0;) {
        const struct sh_process *process = &job->processes[i];

        if (process->state != state)
            continue;
        if (!job->pipefail || state != SH_JOB_DONE || process->status != 0 || process->lost)
            return process;
        if (!last)
            last = process;
    }
    return last;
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

#define COMPLETED_LIMIT 1024

static void remember_completed(struct sh_jobs *jobs, pid_t pid, int status)
{
    struct sh_completed *completed = malloc(sizeof *completed);
    struct sh_completed **tail;

    if (!completed)
        return;
    completed->next = jobs->completed;
    completed->pid = pid;
    completed->status = status;
    jobs->completed = completed;
    jobs->completed_count++;
    if (jobs->completed_count <= COMPLETED_LIMIT)
        return;
    tail = &jobs->completed;
    while ((*tail)->next)
        tail = &(*tail)->next;
    free(*tail);
    *tail = NULL;
    jobs->completed_count--;
}

static void record(struct sh_jobs *jobs, struct sh_job *job,
    struct sh_process *process, int status)
{
    const struct sh_process *last;

    /* First: some systems encode a continue as a kind of stop. */
    if (WIFCONTINUED(status))
        set_state(jobs, job, process, SH_JOB_RUNNING, 0);
    else if (WIFSTOPPED(status))
        set_state(jobs, job, process, SH_JOB_STOPPED, status);
    else {
        set_state(jobs, job, process, SH_JOB_DONE, status);
        if (!job->remember_status || !job->count)
            return;
        last = &job->processes[job->count - 1];
        if (job->pipefail && sh_job_state(job) == SH_JOB_DONE)
            remember_completed(jobs, last->pid, deciding(job)->status);
        else if (!job->pipefail && last == process)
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

        if (completed->pid == pid) {
            *status = completed->status;
            return true;
        }
        link = &completed->next;
    }
    return false;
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
        sh_fatal_signal_wait_begin();
        pid = waitpid(process->pid, &status, options);
        sh_fatal_signal_wait_end();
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

static void note_signal(int signal)
{
    if (signal != SIGCHLD)
        wait_signal = signal;
    else if (child_action != SIG_DFL && child_action != SIG_IGN)
        child_action(signal);
}

void sh_jobs_watch_begin(const struct sh_jobs *jobs, struct sh_jobs_watch *watch)
{
    const struct sh_jobs_traps *traps = jobs->traps;
    sigset_t held;

    sigaction(SIGINT, NULL, &watch->interrupt);
    sigaction(SIGTSTP, NULL, &watch->suspend);
    if (traps)
        held = traps->signals;
    else
        sigemptyset(&held);
    sigaddset(&held, SIGCHLD);
    /* A shell without a handler is meant to end by SIGINT, or to ignore it. */
    if (watch->interrupt.sa_handler != SIG_DFL
        && watch->interrupt.sa_handler != SIG_IGN && !sh_fatal_signal_is_caught(SIGINT))
        sigaddset(&held, SIGINT);
    if (jobs->control)
        sigaddset(&held, SIGTSTP);
    sigprocmask(SIG_BLOCK, &held, &watch->mask);
    wait_signal = 0;
    sigaction(SIGCHLD, NULL, &watch->child);
    child_action = watch->child.sa_handler;
    set_signal(SIGCHLD, note_signal);
    if (sigismember(&held, SIGINT) && !(traps && sigismember(&traps->signals, SIGINT)))
        set_signal(SIGINT, note_signal);
    if (sigismember(&held, SIGTSTP) && !(traps && sigismember(&traps->signals, SIGTSTP)))
        set_signal(SIGTSTP, note_signal);
}

void sh_jobs_watch_end(const struct sh_jobs_watch *watch)
{
    /* Before the mask, so that a late signal meets the shell's own action. */
    sigaction(SIGCHLD, &watch->child, NULL);
    sigaction(SIGINT, &watch->interrupt, NULL);
    sigaction(SIGTSTP, &watch->suspend, NULL);
    sigprocmask(SIG_SETMASK, &watch->mask, NULL);
}

/*
 * Sleep until the process ends or stops, which is then recorded, and return
 * zero, or until a signal tells the shell to stop waiting, and return that.
 */
static int await_process(struct sh_jobs *jobs, struct sh_job *job,
    struct sh_process *process, const struct sh_jobs_watch *watch)
{
    int options = WNOHANG | (jobs->control ? WUNTRACED : 0);
    sigset_t wake_mask = watch->mask;

    /* Even an inherited SIGCHLD block must allow child events during wait. */
    sigdelset(&wake_mask, SIGCHLD);
    while (!wait_process(jobs, job, process, options)) {
        int trapped = jobs->traps ? jobs->traps->pending() : 0;

        if (wait_signal || trapped)
            return wait_signal ? wait_signal : trapped;
        sh_fatal_signal_wait_begin();
        sigsuspend(&wake_mask);
        sh_fatal_signal_wait_end();
    }
    return 0;
}

int sh_jobs_wait_pid(struct sh_jobs *jobs, pid_t pid,
    const struct sh_jobs_watch *watch, int *status)
{
    struct sh_job *owner = NULL;
    struct sh_process *process = find_process(jobs, pid, &owner);
    int raw;

    if (!process) {
        if (sh_jobs_take_completed(jobs, pid, &raw)) {
            *status = wait_status(raw);
        } else {
            *status = 127;
            errno = ECHILD;
        }
        return 0;
    }
    /* This pid stands for the pipeline. */
    if (owner->pipefail && process == &owner->processes[owner->count - 1])
        return sh_jobs_wait_job(jobs, owner, watch, status);
    if (process->state == SH_JOB_RUNNING) {
        int signal = await_process(jobs, owner, process, watch);

        if (signal)
            return signal;
    }
    if (process->lost)
        *status = 127;
    else if (process->state == SH_JOB_STOPPED)
        *status = 128 + WSTOPSIG(process->status);
    else
        *status = wait_status(process->status);
    return 0;
}

int sh_jobs_wait_job(struct sh_jobs *jobs, struct sh_job *job,
    const struct sh_jobs_watch *watch, int *status)
{
    for (size_t i = 0; i < job->count; i++) {
        if (job->processes[i].state == SH_JOB_RUNNING) {
            int signal = await_process(jobs, job, &job->processes[i], watch);

            if (signal)
                return signal;
        }
    }
    *status = sh_job_status(job);
    return 0;
}

int sh_jobs_wait_all(struct sh_jobs *jobs, const struct sh_jobs_watch *watch)
{
    for (struct sh_job *job = jobs->first; job; job = job->next) {
        int status;
        int signal;

        if (sh_job_state(job) == SH_JOB_STOPPED)
            continue;
        signal = sh_jobs_wait_job(jobs, job, watch, &status);
        if (signal)
            return signal;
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

/* The signal if the user has interrupted or stopped the job, or 0. */
static int interruption(const struct sh_job *job)
{
    const struct sh_process *process = deciding(job);

    if (!process || process->lost)
        return 0;
    if (process->state == SH_JOB_STOPPED)
        return WSTOPSIG(process->status);
    return WIFSIGNALED(process->status) && WTERMSIG(process->status) == SIGINT ? SIGINT : 0;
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
        if (jobs->interruption != SIGINT)
            jobs->interruption = interruption(job);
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

bool sh_jobs_have_news(const struct sh_jobs *jobs)
{
    for (const struct sh_job *job = jobs->first; job; job = job->next) {
        if (job->changed)
            return true;
    }
    return false;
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
