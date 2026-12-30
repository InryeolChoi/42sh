#ifndef JOBS_H
#define JOBS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <signal.h>
#include <sys/types.h>
#include <termios.h>

enum sh_job_state { SH_JOB_RUNNING, SH_JOB_STOPPED, SH_JOB_DONE };

struct sh_process {
    pid_t pid;
    enum sh_job_state state;
    int status;
    bool lost;
};

struct sh_job {
    struct sh_job *next;
    int id;
    pid_t pgid;
    bool grouped;
    bool changed;
    bool has_modes;
    struct termios modes;
    unsigned long recency;
    char *command;
    bool remember_status;
    bool pipefail;
    size_t capacity;
    size_t count;
    struct sh_process processes[];
};

#define SH_JOBS_SIGNALS 6

struct sh_completed {
    struct sh_completed *next;
    pid_t pid;
    int status;
};

struct sh_jobs_traps {
    sigset_t signals;
    int (*pending)(void);
};

struct sh_jobs {
    struct sh_job *first;
    struct sh_job *inherited;
    struct sh_completed *completed;
    size_t completed_count;
    unsigned long recency;
    bool control;
    bool child;
    bool own_signals;
    bool notify_now;
    int interruption;
    const struct sh_jobs_traps *traps;
    int terminal;
    pid_t shell_pgid;
    pid_t original_pgid;
    bool has_modes;
    struct termios modes;
    struct sigaction original[SH_JOBS_SIGNALS];
};

enum sh_job_lookup { SH_JOB_FOUND, SH_JOB_NONE, SH_JOB_AMBIGUOUS };
enum sh_job_format { SH_JOB_SHORT, SH_JOB_LONG, SH_JOB_PGID };

bool sh_jobs_init(struct sh_jobs *jobs, int terminal);

void sh_jobs_destroy(struct sh_jobs *jobs);

bool sh_jobs_set_control(struct sh_jobs *jobs, bool on);

bool sh_jobs_have_changes(const struct sh_jobs *jobs);

void sh_jobs_give_back_terminal(struct sh_jobs *jobs);

void sh_jobs_take_back_terminal(struct sh_jobs *jobs);

struct sh_job *sh_job_new(struct sh_jobs *jobs, const char *command,
    size_t capacity);

void sh_job_remember_status(struct sh_job *job);

bool sh_job_add(struct sh_job *job, pid_t pid);

void sh_jobs_set_up_child(struct sh_jobs *jobs, const struct sh_job *job,
    bool foreground);

pid_t sh_fork_holding_sigint(bool pass, sigset_t *before);

pid_t sh_jobs_fork(struct sh_jobs *jobs, const struct sh_job *job, bool foreground,
    sigset_t *before);

void sh_job_discard(struct sh_jobs *jobs, struct sh_job *job);

int sh_job_foreground(struct sh_jobs *jobs, struct sh_job *job, bool resume);

int sh_job_background(struct sh_jobs *jobs, struct sh_job *job, bool resume);

int sh_job_signal(const struct sh_job *job, int signal);

void sh_jobs_note_signal(struct sh_jobs *jobs, pid_t target, int signal);

bool sh_jobs_record_status(struct sh_jobs *jobs, pid_t pid, int status);

void sh_jobs_reap(struct sh_jobs *jobs);

void sh_jobs_notify(struct sh_jobs *jobs, FILE *output);

void sh_jobs_print(struct sh_jobs *jobs, const struct sh_job *job,
    enum sh_job_format format, FILE *output);

void sh_jobs_inherit(struct sh_jobs *jobs, struct sh_jobs *shell, struct sh_job *discard);
struct sh_jobs *sh_jobs_to_show(struct sh_jobs *jobs, struct sh_jobs *view);

enum sh_job_lookup sh_jobs_find(const struct sh_jobs *jobs, const char *spec,
    struct sh_job **job);

enum sh_job_state sh_job_state(const struct sh_job *job);

int sh_job_status(const struct sh_job *job);

bool sh_jobs_have_stopped(const struct sh_jobs *jobs);

bool sh_jobs_have_running(const struct sh_jobs *jobs);

struct sh_jobs_watch {
    struct sigaction child;
    struct sigaction interrupt;
    struct sigaction suspend;
    sigset_t mask;
};

void sh_jobs_watch_begin(const struct sh_jobs *jobs, struct sh_jobs_watch *watch);
void sh_jobs_watch_end(const struct sh_jobs_watch *watch);

int sh_jobs_wait_pid(struct sh_jobs *jobs, pid_t pid,
    const struct sh_jobs_watch *watch, int *status);

int sh_jobs_wait_job(struct sh_jobs *jobs, struct sh_job *job,
    const struct sh_jobs_watch *watch, int *status);

int sh_jobs_wait_all(struct sh_jobs *jobs, const struct sh_jobs_watch *watch);

bool sh_jobs_take_completed(struct sh_jobs *jobs, pid_t pid, int *status);

#endif
