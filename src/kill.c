#include "kill.h"
#include "jobs.h"
#include "signals.h"

#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int usage(void)
{
    fputs("usage: kill [-s signal | -signal] process ...\n"
          "       kill -l [status ...]\n", stderr);
    return 2;
}

static int complain(const char *subject, const char *reason)
{
    fprintf(stderr, "42sh: kill: %s: %s\n", subject, reason);
    return 1;
}

/* The names, or that of the signal in each number, which can be an exit status. */
static int list(char *const numbers[])
{
    int status = 0;

    if (!numbers[0]) {
        const char *before = "";

        for (int i = 1; i < SH_SIGNAL_LIMIT; i++) {
            const char *name = sh_signal_name(i);

            if (name && dprintf(STDOUT_FILENO, "%s%s", before, name) < 0)
                return 1;
            before = name ? " " : before;
        }
        return dprintf(STDOUT_FILENO, "\n") < 0;
    }
    for (size_t i = 0; numbers[i]; i++) {
        char *end;
        long number = strtol(numbers[i], &end, 10);
        const char *name = NULL;

        if (end != numbers[i] && !*end && number > 0 && number < 256)
            name = sh_signal_name((int)(number > 128 ? number - 128 : number));
        if (!name)
            status = complain(numbers[i], "no such signal");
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
        found = sh_jobs_find(sh_jobs_visible(state->jobs, &view), spec, &job);
    if (found != SH_JOB_FOUND)
        return complain(spec, found == SH_JOB_AMBIGUOUS ? "ambiguous job" : "no such job");
    if (sh_job_signal(job, signal) != 0)
        return complain(spec, strerror(errno));
    /* A stopped job would only end once it goes on. */
    if ((signal == SIGTERM || signal == SIGHUP) && sh_job_state(job) == SH_JOB_STOPPED)
        sh_job_signal(job, SIGCONT);
    return 0;
}

static int kill_process(const char *text, int signal)
{
    char *end;
    long pid;

    errno = 0;
    pid = strtol(text, &end, 10);
    if (errno || end == text || *end || pid > INT_MAX || pid < -INT_MAX)
        return complain(text, "not a process or job");
    return kill((pid_t)pid, signal) == 0 ? 0 : complain(text, strerror(errno));
}

int sh_kill_builtin(struct sh_state *state, char *const argv[])
{
    const char *name = NULL;
    int signal = SIGTERM;
    int status = 0;

    argv++;
    if (argv[0] && strcmp(argv[0], "-l") == 0)
        return list(argv + 1 + (argv[1] && strcmp(argv[1], "--") == 0));
    if (argv[0] && argv[0][0] == '-' && strcmp(argv[0], "--") != 0) {
        name = argv[0] + 1;
        /* Neither is the name of a signal. */
        if (strcmp(name, "s") == 0 || strcmp(name, "n") == 0) {
            name = argv[1];
            argv++;
        }
        if (!name || !*name)
            return usage();
        signal = strcmp(name, "0") == 0 ? 0 : sh_signal_number(name);
        if (signal < 0)
            return complain(name, "no such signal");
        argv++;
    }
    if (argv[0] && strcmp(argv[0], "--") == 0)
        argv++;
    if (!argv[0])
        return usage();
    if (state->jobs)
        sh_jobs_reap(state->jobs);
    for (; argv[0]; argv++) {
        if ((argv[0][0] == '%' ? kill_job(state, argv[0], signal)
                               : kill_process(argv[0], signal)) != 0)
            status = 1;
    }
    return status;
}
