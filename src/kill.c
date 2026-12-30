#include "kill.h"
#include "jobs.h"
#include "signals.h"

#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int print_usage(void)
{
    fputs("usage: kill [-s signal | -signal] process ...\n"
          "       kill -l [status ...]\n", stderr);
    return 2;
}

static int print_error(const char *subject, const char *reason)
{
    fprintf(stderr, "42sh: kill: %s: %s\n", subject, reason);
    return 1;
}

static int list_signal_names(char *const numbers[])
{
    int status = 0;

    if (!numbers[0]) {
        const char *before = "";

        for (int i = 1; i < SH_SIGNAL_LIMIT; i++) {
            const char *name = sh_signal_name(i);

            if (name && dprintf(STDOUT_FILENO, "%s%s", before, name) < 0)
                return 1;
            if (name)
                before = " ";
        }
        return dprintf(STDOUT_FILENO, "\n") < 0;
    }
    for (size_t i = 0; numbers[i]; i++) {
        char *end;
        long number = strtol(numbers[i], &end, 10);
        const char *name = NULL;

        if (end != numbers[i] && !*end && number > 128 && number < 256)
            name = sh_signal_name((int)number - 128);
        else if (end != numbers[i] && !*end && number > 0 && number <= 128)
            name = sh_signal_name((int)number);
        if (!name)
            status = print_error(numbers[i], "no such signal");
        else if (dprintf(STDOUT_FILENO, "%s\n", name) < 0)
            return 1;
    }
    return status;
}

static int kill_job(const struct sh_state *state, const char *spec, int signal)
{
    struct sh_job *job = NULL;
    struct sh_jobs view;
    enum sh_job_lookup found = SH_JOB_NONE;

    if (state->jobs)
        found = sh_jobs_find(sh_jobs_to_show(state->jobs, &view), spec, &job);
    if (found == SH_JOB_AMBIGUOUS)
        return print_error(spec, "ambiguous job");
    if (found == SH_JOB_NONE)
        return print_error(spec, "no such job");
    if (sh_job_signal(job, signal) != 0)
        return print_error(spec, strerror(errno));
    if ((signal == SIGTERM || signal == SIGHUP) && sh_job_state(job) == SH_JOB_STOPPED) {
        sh_job_signal(job, SIGCONT);
        signal = SIGCONT;
    }
    for (size_t i = 0; i < job->count; i++)
        sh_jobs_note_signal(state->jobs, job->processes[i].pid, signal);
    return 0;
}

static int kill_process(const struct sh_state *state, const char *text, int signal)
{
    char *end;
    long pid;

    errno = 0;
    pid = strtol(text, &end, 10);
    if (errno || end == text || *end || pid > INT_MAX || pid < -INT_MAX)
        return print_error(text, "not a process or job");
    if (kill((pid_t)pid, signal) != 0)
        return print_error(text, strerror(errno));
    if (state->jobs)
        sh_jobs_note_signal(state->jobs, (pid_t)pid, signal);
    return 0;
}

int sh_kill_builtin(const struct sh_state *state, char *const argv[])
{
    const char *name = NULL;
    int signal = SIGTERM;
    int status = 0;

    argv++;
    if (argv[0] && strcmp(argv[0], "-l") == 0)
        return list_signal_names(argv + 1 + (argv[1] && strcmp(argv[1], "--") == 0));
    if (argv[0] && argv[0][0] == '-' && strcmp(argv[0], "--") != 0) {
        name = argv[0] + 1;
        if (strcmp(name, "s") == 0 || strcmp(name, "n") == 0) {
            name = argv[1];
            argv++;
        }
        if (!name || !*name)
            return print_usage();
        if (strcmp(name, "0") == 0)
            signal = 0;
        else
            signal = sh_signal_number(name);
        if (signal < 0)
            return print_error(name, "no such signal");
        argv++;
    }
    if (argv[0] && strcmp(argv[0], "--") == 0)
        argv++;
    if (!argv[0])
        return print_usage();
    if (state->jobs)
        sh_jobs_reap(state->jobs);
    for (; argv[0]; argv++) {
        if (argv[0][0] == '%')
            status |= kill_job(state, argv[0], signal);
        else
            status |= kill_process(state, argv[0], signal);
    }
    return status;
}
