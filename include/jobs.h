#ifndef JOBS_H
#define JOBS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <signal.h>
#include <sys/types.h>
#include <termios.h>

/*
 * Job registry for one shell process.
 *
 * Launching, for a pipeline of n processes:
 *
 *     job = sh_job_new(jobs, text, n);           before the first fork
 *     n times: pid = fork();
 *         child:  sh_jobs_child(jobs, job, foreground); redirect; exec
 *         parent: sh_job_add(job, pid);          before the next fork
 *     status = sh_job_foreground(jobs, job, false);   or, for a & list,
 *     sh_job_background(jobs, job, false);
 *
 * Caller responsibilities:
 * - Reap no registered pid elsewhere and leave SIGCHLD at its default, or
 *   statuses are lost (reported as 127). The registry waits only for its own
 *   pids, so other children stay available to their owners.
 * - Call sh_jobs_reap and sh_jobs_notify before each prompt. No signal handler
 *   is installed here; one for SIGCHLD should only set a flag, as that of the
 *   line editor does, which also reaps while it waits for input.
 * - Set SIGINT and SIGQUIT for the shell itself, after sh_jobs_init.
 * - Have the line editor restore normal terminal modes before sh_job_new or a
 *   resume: the modes found there are what the shell gets back afterwards.
 * - If fork fails midway, close the pipes, then sh_job_signal(job, SIGKILL)
 *   and sh_job_foreground. With no process yet, use sh_job_discard.
 * - Without job control, give a background job /dev/null as standard input.
 */

enum sh_job_state { SH_JOB_RUNNING, SH_JOB_STOPPED, SH_JOB_DONE };

struct sh_process {
    pid_t pid;
    enum sh_job_state state;
    int status; /* As from waitpid; meaningful unless running. */
    bool lost;  /* Someone else took the status. */
};

/* Read-only for callers. */
struct sh_job {
    struct sh_job *next;
    int id;
    pid_t pgid;           /* First pid. A real group only if grouped. */
    bool grouped;
    bool changed;         /* Stopped or done, and not yet reported. */
    bool has_modes;
    struct termios modes; /* Terminal modes of the job when it stopped. */
    unsigned long recency;
    char *command;
    bool remember_status; /* Keep this job's last process status. */
    bool pipefail; /* Its status is the last one that is not 0. */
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

/* Signals that also end a wait. Their handlers note them for pending. */
struct sh_jobs_traps {
    sigset_t signals;
    int (*pending)(void); /* One that has come, or 0. */
};

struct sh_jobs {
    struct sh_job *first; /* Ascending id. */
    struct sh_job *inherited; /* Those of the shell that this one is a child of. */
    struct sh_completed *completed; /* Finished background statuses, newest first. */
    size_t completed_count;
    unsigned long recency;
    bool control;
    bool child;
    bool own_signals; /* original is valid: the shell has set its own. */
    bool notify_now; /* Report changes also while a line is being typed. */
    /*
     * The signal that ended or stopped the last foreground job. SIGINT stays, also
     * after other jobs, until the owner has set this to 0.
     */
    int interruption;
    const struct sh_jobs_traps *traps; /* Null if no other signal ends a wait. */
    int terminal;
    pid_t shell_pgid;
    pid_t original_pgid;
    bool has_modes;
    struct termios modes;
    struct sigaction original[SH_JOBS_SIGNALS];
};

enum sh_job_lookup { SH_JOB_FOUND, SH_JOB_NONE, SH_JOB_AMBIGUOUS };
enum sh_job_format { SH_JOB_SHORT, SH_JOB_LONG, SH_JOB_PGID };

/*
 * Start a registry. With a terminal descriptor, also enable job control: wait
 * to be in the foreground, take a process group and the terminal, and ignore
 * SIGTSTP, SIGTTIN and SIGTTOU. Pass -1 for a noninteractive shell. Returns
 * false if job control was requested but is unavailable; the registry is
 * usable without it either way. The descriptor is duplicated.
 */
bool sh_jobs_init(struct sh_jobs *jobs, int terminal);

/*
 * Free everything and hand back the terminal and signals. Processes are not
 * signaled or waited for. Also safe in a child, where it only frees.
 */
void sh_jobs_destroy(struct sh_jobs *jobs);

/*
 * Turn job control on or off for new jobs. A shell that did not begin with it only
 * needs process groups; it uses the terminal if it is in its foreground. False if
 * that is not possible.
 */
bool sh_jobs_set_control(struct sh_jobs *jobs, bool on);

/* Is there anything for sh_jobs_notify to print? */
bool sh_jobs_have_news(const struct sh_jobs *jobs);

/* Hand back only the terminal and signals, to run a program in place of the shell. */
void sh_jobs_release(struct sh_jobs *jobs);

/* Take them again after that failed. */
void sh_jobs_retake(struct sh_jobs *jobs);

/* Create a job able to hold capacity processes. Null when out of memory. */
struct sh_job *sh_job_new(struct sh_jobs *jobs, const char *command,
    size_t capacity);

/* Mark the job whose final process status is retained for wait. */
void sh_job_remember_status(struct sh_job *job);

/* Parent side of fork. False only if capacity is exceeded. */
bool sh_job_add(struct sh_job *job, pid_t pid);

/*
 * Child side of fork: join the group, take the terminal if foreground, and
 * restore signals. The registry then belongs to the parent and is inert. A
 * child that runs more jobs must destroy it and init again with -1.
 */
void sh_jobs_child(struct sh_jobs *jobs, const struct sh_job *job,
    bool foreground);

/*
 * fork with SIGINT held back. The child sets its signals and then restores the mask in
 * before. A Ctrl-C that comes during the fork may miss the child; with pass, the shell
 * hands it on, or it would wait for a child that nothing has told to stop.
 */
pid_t sh_fork(bool pass, sigset_t *before);

/*
 * sh_fork, and sh_jobs_child in the child. A SIGINT that comes meanwhile waits until the
 * child has its own signals, or the handler of the shell would take it there. A
 * background job never sees it.
 */
pid_t sh_jobs_fork(struct sh_jobs *jobs, const struct sh_job *job, bool foreground);

/* Forget a job without waiting, normally one with no processes. */
void sh_job_discard(struct sh_jobs *jobs, struct sh_job *job);

/*
 * Wait until the job is done or, with job control, stopped, then take back the
 * terminal and its modes. resume continues a stopped or background job (fg).
 * Returns the shell status, 128 + signal if stopped or killed. A job that is
 * done has been freed; one that stopped is reported by sh_jobs_notify.
 */
int sh_job_foreground(struct sh_jobs *jobs, struct sh_job *job, bool resume);

/* Make a new job, or with resume a stopped one (bg), run in the background.
 * Returns 0, or 1 after a diagnostic. */
int sh_job_background(struct sh_jobs *jobs, struct sh_job *job, bool resume);

/* Signal every live process of the job. Returns 0, or -1 with errno. */
int sh_job_signal(const struct sh_job *job, int signal);

/* Record a waitpid status obtained elsewhere. False if pid is unknown. */
bool sh_jobs_record(struct sh_jobs *jobs, pid_t pid, int status);

/* Collect all pending state changes without blocking. */
void sh_jobs_reap(struct sh_jobs *jobs);

/* Print unreported stops and completions, and free completed jobs. A null
 * output only frees, as a noninteractive shell wants. */
void sh_jobs_notify(struct sh_jobs *jobs, FILE *output);

/* The jobs builtin: print one job, or all if null. Call sh_jobs_reap first.
 * Completed jobs count as reported and are freed. */
void sh_jobs_print(struct sh_jobs *jobs, struct sh_job *job,
    enum sh_job_format format, FILE *output);

/*
 * Begin the registry of a child, which keeps the jobs of the shell, without discard, only
 * to show or signal them. sh_jobs_visible gives them as a registry while the child has
 * none of its own; otherwise it returns jobs.
 */
void sh_jobs_inherit(struct sh_jobs *jobs, struct sh_jobs *shell, struct sh_job *discard);
struct sh_jobs *sh_jobs_visible(struct sh_jobs *jobs, struct sh_jobs *view);

/* Resolve %n, %%, %+, %-, %, %prefix or %?substring; null means current. */
enum sh_job_lookup sh_jobs_find(const struct sh_jobs *jobs, const char *spec,
    struct sh_job **job);

enum sh_job_state sh_job_state(const struct sh_job *job);

/* Shell status of a stopped or completed job: from its last process, or see pipefail. */
int sh_job_status(const struct sh_job *job);

/* True when at least one registered job is stopped. */
bool sh_jobs_have_stopped(const struct sh_jobs *jobs);

/* True when at least one registered job is still running. */
bool sh_jobs_have_running(const struct sh_jobs *jobs);

/* What to restore after sh_jobs_watch_end. */
struct sh_jobs_watch {
    struct sigaction child;
    struct sigaction interrupt;
    struct sigaction suspend;
    sigset_t mask;
};

/*
 * The functions below that wait need a watch, begun once for all of them. In
 * between, SIGCHLD is held back until the shell sleeps, and so are SIGINT, if
 * the shell handles it, and SIGTSTP under job control. None can be missed.
 */
void sh_jobs_watch_begin(const struct sh_jobs *jobs, struct sh_jobs_watch *watch);
void sh_jobs_watch_end(const struct sh_jobs_watch *watch);

/*
 * These return zero once there is a status, which may well be 130 if a child
 * ended with it. Otherwise they return the signal, SIGINT, SIGTSTP or a trap, that told
 * the shell to stop waiting; the job is as it was and *status is not set.
 * Under job control a process that stops, or was stopped, ends the wait for it
 * with 128 + its stop signal.
 */

/* Wait for one process. An unknown one gives 127 with errno ECHILD. */
int sh_jobs_wait_pid(struct sh_jobs *jobs, pid_t pid,
    const struct sh_jobs_watch *watch, int *status);

/* Wait for all processes in a job; for its status see sh_job_status. */
int sh_jobs_wait_job(struct sh_jobs *jobs, struct sh_job *job,
    const struct sh_jobs_watch *watch, int *status);

/* Wait for all running jobs. Stopped jobs are left alone. */
int sh_jobs_wait_all(struct sh_jobs *jobs, const struct sh_jobs_watch *watch);

/* Find a retained finished status. False when it is unknown. */
bool sh_jobs_take_completed(struct sh_jobs *jobs, pid_t pid, int *status);

#endif
