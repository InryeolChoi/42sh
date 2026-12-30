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

static const int job_signals[SH_JOBS_SIGNALS] = {
    SIGINT, SIGQUIT, SIGTSTP, SIGTTIN, SIGTTOU, SIGTERM
};
#define FIRST_IGNORED 2

#define FOREGROUND_TRIES 16

static volatile sig_atomic_t wait_signal;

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

static bool get_terminal_modes(int terminal, struct termios *modes)
{
    int result;

    do {
        result = tcgetattr(terminal, modes);
    } while (result < 0 && errno == EINTR);
    return result == 0;
}

static void set_terminal_modes(int terminal, const struct termios *modes)
{
    int result;

    do {
        result = tcsetattr(terminal, TCSADRAIN, modes);
    } while (result < 0 && errno == EINTR);
}

static bool wait_until_in_foreground(int terminal)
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

static bool enable_job_control(struct sh_jobs *jobs, int terminal)
{
    jobs->terminal = fcntl(terminal, F_DUPFD_CLOEXEC, 100);
    if (jobs->terminal < 0)
        jobs->terminal = fcntl(terminal, F_DUPFD_CLOEXEC, 10);
    if (jobs->terminal < 0)
        return false;
    if (!wait_until_in_foreground(jobs->terminal))
        return false;
    jobs->original_pgid = getpgrp();
    for (size_t i = FIRST_IGNORED; i < SH_JOBS_SIGNALS; i++)
        set_signal(job_signals[i], SIG_IGN);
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
    jobs->control = enable_job_control(jobs, terminal);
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

static struct sigaction own_actions[SH_JOBS_SIGNALS];

void sh_jobs_give_back_terminal(struct sh_jobs *jobs)
{
    if (!jobs->own_signals)
        return;
    for (size_t i = 0; i < SH_JOBS_SIGNALS; i++)
        sigaction(job_signals[i], NULL, &own_actions[i]);
    if (jobs->original_pgid != jobs->shell_pgid) {
        set_foreground(jobs->terminal, jobs->original_pgid);
        setpgid(0, jobs->original_pgid);
    }
    restore_signals(jobs);
}

void sh_jobs_take_back_terminal(struct sh_jobs *jobs)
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
    sh_jobs_give_back_terminal(jobs);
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
        shell->control = false;
        shell->own_signals = false;
        sh_jobs_destroy(shell);
    }
    sh_jobs_init(jobs, -1);
    jobs->inherited = kept;
}

struct sh_jobs *sh_jobs_to_show(struct sh_jobs *jobs, struct sh_jobs *view)
{
    if (jobs->first || !jobs->inherited)
        return jobs;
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
    if (jobs->control)
        jobs->has_modes = get_terminal_modes(jobs->terminal, &jobs->modes);
    return job;
}

bool sh_job_add(struct sh_job *job, pid_t pid)
{
    if (job->count == job->capacity)
        return false;
    if (job->pgid == 0)
        job->pgid = pid;
    if (job->grouped)
        setpgid(pid, job->pgid);
    job->processes[job->count++].pid = pid;
    return true;
}

void sh_job_remember_status(struct sh_job *job)
{
    job->remember_status = true;
}

void sh_jobs_set_up_child(struct sh_jobs *jobs, const struct sh_job *job,
    bool foreground)
{
    if (jobs->control) {
        pid_t pgid = job->pgid ? job->pgid : getpid();

        setpgid(0, pgid);
        if (foreground)
            set_foreground(jobs->terminal, pgid);
        restore_signals(jobs);
    } else if (jobs->own_signals) {
        sigaction(SIGINT, &jobs->original[0], NULL);
        sigaction(SIGQUIT, &jobs->original[1], NULL);
        sigaction(SIGTERM, &jobs->original[SH_JOBS_SIGNALS - 1], NULL);
    }
    if (!jobs->control && !foreground) {
        set_signal(SIGINT, SIG_IGN);
        set_signal(SIGQUIT, SIG_IGN);
    }
    jobs->control = false;
    jobs->own_signals = false;
    jobs->child = true;
}

pid_t sh_fork_holding_sigint(bool pass, sigset_t *before)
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

static void stop_ignoring(const struct sh_jobs *jobs, struct sigaction own[SH_JOBS_SIGNALS])
{
    for (size_t i = 0; i < SH_JOBS_SIGNALS; i++) {
        bool restored_in_child = jobs->control || job_signals[i] == SIGINT
            || job_signals[i] == SIGQUIT || job_signals[i] == SIGTERM;

        sigaction(job_signals[i], NULL, &own[i]);
        if (own[i].sa_handler == SIG_IGN && restored_in_child)
            set_signal(job_signals[i], SIG_DFL);
    }
}

static void ignore_again(const struct sigaction own[SH_JOBS_SIGNALS])
{
    for (size_t i = 0; i < SH_JOBS_SIGNALS; i++) {
        if (own[i].sa_handler == SIG_IGN)
            sigaction(job_signals[i], &own[i], NULL);
    }
}

pid_t sh_jobs_fork(struct sh_jobs *jobs, const struct sh_job *job, bool foreground,
    sigset_t *before)
{
    struct sigaction own[SH_JOBS_SIGNALS];
    struct sigaction action;
    sigset_t held;
    sigset_t during_fork;
    pid_t pid;
    int error;

    sigaction(SIGINT, NULL, &action);
    sigemptyset(&held);
    for (size_t i = 0; i < SH_JOBS_SIGNALS; i++)
        sigaddset(&held, job_signals[i]);
    sigprocmask(SIG_BLOCK, &held, before);
    if (jobs->own_signals)
        stop_ignoring(jobs, own);
    pid = sh_fork_holding_sigint(foreground && (jobs->own_signals || action.sa_handler == SIG_DFL
        || sh_fatal_signal_is_caught(SIGINT)), &during_fork);
    if (pid == 0) {
        sh_jobs_set_up_child(jobs, job, foreground);
        return 0;
    }
    error = errno;
    if (jobs->own_signals)
        ignore_again(own);
    sigprocmask(SIG_SETMASK, before, NULL);
    errno = error;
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

static const struct sh_process *process_deciding_status(const struct sh_job *job)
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
    const struct sh_process *process = process_deciding_status(job);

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

static void set_process_state(struct sh_jobs *jobs, struct sh_job *job,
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

static void record_wait_status(struct sh_jobs *jobs, struct sh_job *job,
    struct sh_process *process, int status)
{
    const struct sh_process *last;

    if (WIFCONTINUED(status))
        set_process_state(jobs, job, process, SH_JOB_RUNNING, 0);
    else if (WIFSTOPPED(status))
        set_process_state(jobs, job, process, SH_JOB_STOPPED, status);
    else {
        set_process_state(jobs, job, process, SH_JOB_DONE, status);
        if (!job->remember_status || !job->count)
            return;
        last = &job->processes[job->count - 1];
        if (job->pipefail && sh_job_state(job) == SH_JOB_DONE)
            remember_completed(jobs, last->pid, process_deciding_status(job)->status);
        else if (!job->pipefail && last == process)
            remember_completed(jobs, process->pid, status);
    }
}

bool sh_jobs_record_status(struct sh_jobs *jobs, pid_t pid, int status)
{
    for (struct sh_job *job = jobs->first; job; job = job->next) {
        for (size_t i = 0; i < job->count; i++) {
            struct sh_process *process = &job->processes[i];

            if (process->pid == pid && process->state != SH_JOB_DONE) {
                record_wait_status(jobs, job, process, status);
                return true;
            }
        }
    }
    return false;
}

static void drop_completed(struct sh_jobs *jobs, struct sh_completed **link)
{
    struct sh_completed *completed = *link;

    *link = completed->next;
    free(completed);
    jobs->completed_count--;
}

bool sh_jobs_take_completed(struct sh_jobs *jobs, pid_t pid, int *status)
{
    struct sh_completed **link = &jobs->completed;

    while (*link) {
        struct sh_completed *completed = *link;

        if (completed->pid == pid) {
            *status = completed->status;
            drop_completed(jobs, link);
            return true;
        }
        link = &completed->next;
    }
    return false;
}

static void forget_job(struct sh_jobs *jobs, struct sh_job *job)
{
    int status;

    if (job->count > 0)
        sh_jobs_take_completed(jobs, job->processes[job->count - 1].pid, &status);
    sh_job_discard(jobs, job);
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

static bool collect_process_change(struct sh_jobs *jobs, struct sh_job *job,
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
        set_process_state(jobs, job, process, SH_JOB_DONE, 0);
    } else {
        record_wait_status(jobs, job, process, status);
    }
    return true;
}

static void reap_job(struct sh_jobs *jobs, struct sh_job *job)
{
    for (size_t i = 0; i < job->count; i++) {
        while (job->processes[i].state != SH_JOB_DONE
            && collect_process_change(jobs, job, &job->processes[i],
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

static int shell_status_from_wait(int status)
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
    sigaction(SIGCHLD, &watch->child, NULL);
    sigaction(SIGINT, &watch->interrupt, NULL);
    sigaction(SIGTSTP, &watch->suspend, NULL);
    sigprocmask(SIG_SETMASK, &watch->mask, NULL);
}

static int wait_for_process(struct sh_jobs *jobs, struct sh_job *job,
    struct sh_process *process, const struct sh_jobs_watch *watch)
{
    int options = WNOHANG;
    sigset_t wake_mask = watch->mask;

    if (jobs->control)
        options |= WUNTRACED;
    sigdelset(&wake_mask, SIGCHLD);
    while (!collect_process_change(jobs, job, process, options)) {
        int trapped = jobs->traps ? jobs->traps->pending() : 0;

        if (wait_signal)
            return wait_signal;
        if (trapped)
            return trapped;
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
            *status = shell_status_from_wait(raw);
        } else {
            *status = 127;
            errno = ECHILD;
        }
        return 0;
    }
    if (process == &owner->processes[owner->count - 1])
        return sh_jobs_wait_job(jobs, owner, watch, status);
    if (process->state == SH_JOB_RUNNING) {
        int signal = wait_for_process(jobs, owner, process, watch);

        if (signal)
            return signal;
    }
    if (process->lost)
        *status = 127;
    else if (process->state == SH_JOB_STOPPED)
        *status = 128 + WSTOPSIG(process->status);
    else
        *status = shell_status_from_wait(process->status);
    return 0;
}

int sh_jobs_wait_job(struct sh_jobs *jobs, struct sh_job *job,
    const struct sh_jobs_watch *watch, int *status)
{
    for (size_t i = 0; i < job->count; i++) {
        if (job->processes[i].state == SH_JOB_RUNNING) {
            int signal = wait_for_process(jobs, job, &job->processes[i], watch);

            if (signal)
                return signal;
        }
    }
    *status = sh_job_status(job);
    if (sh_job_state(job) == SH_JOB_DONE)
        forget_job(jobs, job);
    return 0;
}

int sh_jobs_wait_all(struct sh_jobs *jobs, const struct sh_jobs_watch *watch)
{
    struct sh_job *next;

    for (struct sh_job *job = jobs->first; job; job = next) {
        int status;
        int signal;

        next = job->next;
        if (sh_job_state(job) == SH_JOB_STOPPED)
            continue;
        signal = sh_jobs_wait_job(jobs, job, watch, &status);
        if (signal)
            return signal;
    }
    while (jobs->completed)
        drop_completed(jobs, &jobs->completed);
    return 0;
}

int sh_job_signal(const struct sh_job *job, int signal)
{
    int result = -1;

    errno = ESRCH;
    for (size_t i = 0; i < job->count; i++) {
        if (job->processes[i].state == SH_JOB_DONE)
            continue;
        if (job->grouped)
            return kill(-job->pgid, signal);
        if (kill(job->processes[i].pid, signal) == 0)
            result = 0;
    }
    return result;
}

static int report_job_error(const char *reason)
{
    fprintf(stderr, "42sh: %s\n", reason);
    return 1;
}

void sh_jobs_note_signal(struct sh_jobs *jobs, pid_t target, int signal)
{
    if (signal != SIGKILL && signal != SIGCONT)
        return;
    for (struct sh_job *job = jobs->first; job; job = job->next) {
        for (size_t i = 0; i < job->count; i++) {
            struct sh_process *process = &job->processes[i];

            if (process->state == SH_JOB_STOPPED
                && (target == process->pid || (job->grouped && target == -job->pgid)))
                set_process_state(jobs, job, process, SH_JOB_RUNNING, 0);
        }
    }
}

static bool can_resume(const struct sh_jobs *jobs, const struct sh_job *job)
{
    return jobs->control && job->grouped;
}

static int continue_job(struct sh_jobs *jobs, struct sh_job *job)
{
    for (size_t i = 0; i < job->count; i++) {
        if (job->processes[i].state == SH_JOB_STOPPED)
            set_process_state(jobs, job, &job->processes[i], SH_JOB_RUNNING, 0);
    }
    return sh_job_signal(job, SIGCONT);
}

static bool ended_normally(const struct sh_job *job)
{
    const struct sh_process *process = process_deciding_status(job);

    return process && !process->lost && process->state == SH_JOB_DONE
        && WIFEXITED(process->status);
}

static void reclaim_terminal(struct sh_jobs *jobs, struct sh_job *job)
{
    if (sh_job_state(job) == SH_JOB_STOPPED)
        job->has_modes = get_terminal_modes(jobs->terminal, &job->modes);
    if (!set_foreground(jobs->terminal, jobs->shell_pgid))
        perror("42sh: cannot reclaim the terminal");
    if (jobs->has_modes && !ended_normally(job))
        set_terminal_modes(jobs->terminal, &jobs->modes);
}

static bool any_process_interrupted(const struct sh_job *job)
{
    for (size_t i = 0; i < job->count; i++) {
        const struct sh_process *process = &job->processes[i];

        if (process->state == SH_JOB_DONE && !process->lost
            && WIFSIGNALED(process->status) && WTERMSIG(process->status) == SIGINT)
            return true;
    }
    return false;
}

static void describe_interruption(const struct sh_job *job)
{
    const struct sh_process *process = process_deciding_status(job);

    if (!process || process->lost)
        return;
    if (process->state == SH_JOB_STOPPED || any_process_interrupted(job))
        fputc('\n', stderr);
    else if (WIFSIGNALED(process->status)
        && WTERMSIG(process->status) != SIGPIPE)
        fprintf(stderr, "%s\n", strsignal(WTERMSIG(process->status)));
}

static int interrupting_signal(const struct sh_job *job)
{
    const struct sh_process *process = process_deciding_status(job);

    if (!process || process->lost)
        return 0;
    if (process->state == SH_JOB_STOPPED)
        return WSTOPSIG(process->status);
    return any_process_interrupted(job) ? SIGINT : 0;
}

int sh_job_foreground(struct sh_jobs *jobs, struct sh_job *job, bool resume)
{
    int options = job->grouped ? WUNTRACED : 0;
    int status;

    if (jobs->child || (resume && !can_resume(jobs, job)))
        return report_job_error("no job control");
    if (resume) {
        reap_job(jobs, job);
        jobs->has_modes = get_terminal_modes(jobs->terminal, &jobs->modes);
    }
    if (job->grouped && sh_job_state(job) != SH_JOB_DONE) {
        set_foreground(jobs->terminal, job->pgid);
        if (resume) {
            if (job->has_modes)
                set_terminal_modes(jobs->terminal, &job->modes);
            continue_job(jobs, job);
        }
    }
    for (size_t i = 0; i < job->count; i++) {
        while (job->processes[i].state == SH_JOB_RUNNING
            || (!job->grouped && job->processes[i].state != SH_JOB_DONE))
            collect_process_change(jobs, job, &job->processes[i], options);
    }
    if (job->grouped) {
        reclaim_terminal(jobs, job);
        describe_interruption(job);
        if (jobs->interruption != SIGINT)
            jobs->interruption = interrupting_signal(job);
    }
    status = sh_job_status(job);
    if (sh_job_state(job) == SH_JOB_DONE)
        forget_job(jobs, job);
    return status;
}

static void remember_resumed_job(struct sh_jobs *jobs, struct sh_job *job)
{
    const struct sh_process *last = &job->processes[job->count - 1];

    if (job->remember_status)
        return;
    job->remember_status = true;
    if (!job->pipefail && last->state == SH_JOB_DONE)
        remember_completed(jobs, last->pid, last->status);
}

int sh_job_background(struct sh_jobs *jobs, struct sh_job *job, bool resume)
{
    if (jobs->child || (resume && !can_resume(jobs, job)))
        return report_job_error("no job control");
    if (resume) {
        reap_job(jobs, job);
        if (sh_job_state(job) == SH_JOB_DONE)
            return report_job_error("job has terminated");
        if (continue_job(jobs, job) < 0) {
            perror("42sh: cannot continue job");
            return 1;
        }
        remember_resumed_job(jobs, job);
    }
    job->recency = ++jobs->recency;
    return 0;
}

static bool is_preferred_default(const struct sh_job *a, const struct sh_job *b)
{
    static const int rank[] = {
        [SH_JOB_STOPPED] = 2, [SH_JOB_RUNNING] = 1, [SH_JOB_DONE] = 0
    };
    int rank_a = rank[sh_job_state(a)];
    int rank_b = rank[sh_job_state(b)];

    if (rank_a != rank_b)
        return rank_a > rank_b;
    return a->recency > b->recency;
}

static void find_default_jobs(const struct sh_jobs *jobs, struct sh_job **current,
    struct sh_job **previous)
{
    *current = NULL;
    *previous = NULL;
    for (struct sh_job *job = jobs->first; job; job = job->next) {
        if (job->count == 0)
            continue;
        if (!*current || is_preferred_default(job, *current)) {
            *previous = *current;
            *current = job;
        } else if (!*previous || is_preferred_default(job, *previous)) {
            *previous = job;
        }
    }
}

static const char *stop_signal_name(int signal)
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
    const struct sh_process *process = process_deciding_status(job);

    if (!process || process->state == SH_JOB_RUNNING)
        fputs("Running", output);
    else if (process->state == SH_JOB_STOPPED)
        fputs(stop_signal_name(WSTOPSIG(process->status)), output);
    else if (!process->lost && WIFSIGNALED(process->status))
        fputs(strsignal(WTERMSIG(process->status)), output);
    else if (sh_job_status(job) != 0)
        fprintf(output, "Done(%d)", sh_job_status(job));
    else
        fputs("Done", output);
}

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

    find_default_jobs(jobs, &current, &previous);
    for (struct sh_job *job = jobs->first; job; job = next) {
        char marker = ' ';

        if (job == current)
            marker = '+';
        else if (job == previous)
            marker = '-';
        next = job->next;
        if (job->count == 0 || (only && job != only)
            || (changed_only && !job->changed))
            continue;
        if (output)
            print_job(job, marker, format, output);
        if (format == SH_JOB_PGID)
            continue;
        job->changed = false;
        if (sh_job_state(job) != SH_JOB_DONE)
            continue;
        if (changed_only)
            sh_job_discard(jobs, job);
        else
            forget_job(jobs, job);
    }
}

bool sh_jobs_have_changes(const struct sh_jobs *jobs)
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

void sh_jobs_print(struct sh_jobs *jobs, const struct sh_job *job,
    enum sh_job_format format, FILE *output)
{
    report_jobs(jobs, job, false, format, output);
}

static bool parse_job_number(const char *text, int *id)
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

static bool job_matches(const struct sh_job *job, const char *spec)
{
    int id;

    if (parse_job_number(spec, &id))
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
    find_default_jobs(jobs, &current, &previous);
    if (!spec || !*spec || strcmp(spec, "%") == 0 || strcmp(spec, "+") == 0) {
        *job = current;
    } else if (strcmp(spec, "-") == 0) {
        *job = previous ? previous : current;
    } else {
        for (struct sh_job *each = jobs->first; each; each = each->next) {
            if (each->count == 0 || !job_matches(each, spec))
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
