/*
 *   cc -std=c11 -Iinclude -D_POSIX_C_SOURCE=200809L tests/jobs.c src/jobs.c
 *
 * Registry cases use real children without a terminal. Terminal cases run a
 * small shell as session leader on its own PTY; the outer process drains the
 * other side, and jobs type control characters there themselves.
 */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#define _DEFAULT_SOURCE
#include "jobs.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* 120 s: the sanitizer build of gcc-16 on macOS needs about 30 s for "fast exits". */
#define TIME_LIMIT 120
#define CHECK(condition) check((condition), #condition, __LINE__)

static struct sh_jobs jobs;
static int report_fd;
static int keyboard = -1; /* Master side of the PTY. */
static int failed;

static void check(bool ok, const char *what, int line)
{
    if (ok)
        return;
    failed = 1;
    dprintf(report_fd, "tests/jobs.c:%d: %s\n", line, what);
}

static void pause_ms(long ms)
{
    struct timespec delay = {ms / 1000, ms % 1000 * 1000000};

    nanosleep(&delay, NULL);
}

/* Children: each runs as a process of a job and exits with its result. */

static int run_true(void) { return 0; }
static int run_three(void) { return 3; }

static int run_forever(void)
{
    for (;;)
        pause();
    return 0;
}

static int run_terminated(void)
{
    raise(SIGTERM);
    return 99;
}

static struct sh_job *start(const char *command, bool foreground, size_t count,
    int (*const run[])(void))
{
    struct sh_job *job = sh_job_new(&jobs, command, count);

    if (!job)
        exit(1);
    fflush(NULL);
    for (size_t i = 0; i < count; i++) {
        pid_t pid = fork();

        if (pid == 0) {
            sh_jobs_set_up_child(&jobs, job, foreground);
            _exit(run[i]());
        }
        if (pid < 0 || !sh_job_add(job, pid))
            exit(1);
    }
    return job;
}

static struct sh_job *start_one(const char *command, bool foreground,
    int (*run)(void))
{
    int (*const list[])(void) = {run};

    return start(command, foreground, 1, list);
}

static int run_foreground(int (*run)(void))
{
    return sh_job_foreground(&jobs, start_one("fg", true, run), false);
}

/* Reap until the job reaches a state; false after a generous delay. */
static bool reaches(struct sh_job *job, enum sh_job_state state)
{
    for (int i = 0; i < 1000; i++) {
        sh_jobs_reap(&jobs);
        if (sh_job_state(job) == state)
            return true;
        pause_ms(5);
    }
    return false;
}

/* Does printing produce exactly this text? A null format means notify. */
static bool prints(struct sh_job *job, const enum sh_job_format *format,
    const char *expected)
{
    char text[1024];
    FILE *file = tmpfile();
    size_t length;

    if (!file)
        return false;
    if (format)
        sh_jobs_print(&jobs, job, *format, file);
    else
        sh_jobs_notify(&jobs, file);
    rewind(file);
    length = fread(text, 1, sizeof text - 1, file);
    text[length] = '\0';
    fclose(file);
    if (strcmp(text, expected) == 0)
        return true;
    dprintf(report_fd, "want: %s\ngot: %s\n", expected, text);
    return false;
}

static const enum sh_job_format brief = SH_JOB_SHORT;

static void test_statuses(void)
{
    int (*const last_fails[])(void) = {run_true, run_three};
    int (*const last_works[])(void) = {run_three, run_terminated, run_true};

    CHECK(sh_jobs_init(&jobs, -1) && !jobs.control);
    CHECK(run_foreground(run_true) == 0);
    CHECK(run_foreground(run_three) == 3);
    CHECK(run_foreground(run_terminated) == 128 + SIGTERM);
    CHECK(sh_job_foreground(&jobs, start("p", true, 2, last_fails), false) == 3);
    CHECK(sh_job_foreground(&jobs, start("p", true, 3, last_works), false) == 0);
    CHECK(!jobs.first);
    CHECK(waitpid(-1, NULL, WNOHANG) < 0 && errno == ECHILD);
}

static void test_background(void)
{
    struct sh_job *job;
    char expected[64];

    sh_jobs_init(&jobs, -1);
    job = start_one("sleeper", false, run_forever);
    CHECK(sh_job_background(&jobs, job, false) == 0);
    sh_jobs_reap(&jobs); /* Must not block. */
    CHECK(prints(NULL, NULL, ""));
    CHECK(prints(NULL, &brief, "[1] + Running sleeper\n"));

    CHECK(sh_job_signal(job, SIGSTOP) == 0 && reaches(job, SH_JOB_STOPPED));
    CHECK(sh_job_status(job) == 128 + SIGSTOP);
    CHECK(prints(NULL, NULL, "[1] + Stopped (SIGSTOP) sleeper\n"));
    CHECK(prints(NULL, NULL, ""));
    CHECK(sh_job_signal(job, SIGCONT) == 0 && reaches(job, SH_JOB_RUNNING));
    CHECK(prints(NULL, NULL, ""));

    /* No terminal, so no fg or bg; the job is untouched. */
    CHECK(sh_job_foreground(&jobs, job, true) == 1);
    CHECK(sh_job_background(&jobs, job, true) == 1);
    CHECK(sh_job_signal(job, SIGTERM) == 0 && reaches(job, SH_JOB_DONE));
    CHECK(sh_job_status(job) == 128 + SIGTERM);
    CHECK(sh_job_signal(job, SIGTERM) == -1 && errno == ESRCH);
    snprintf(expected, sizeof expected, "[1] + %s sleeper\n", strsignal(SIGTERM));
    CHECK(prints(NULL, NULL, expected) && !jobs.first);

    job = start_one("three", false, run_three);
    CHECK(reaches(job, SH_JOB_DONE) && prints(NULL, &brief, "[1] + Done(3) three\n"));
    CHECK(!jobs.first);
    job = start_one("quiet", false, run_true);
    CHECK(reaches(job, SH_JOB_DONE));
    sh_jobs_notify(&jobs, NULL);
    CHECK(!jobs.first);
}

/* Children the registry does not know belong to someone else. */
static void test_foreign_children(void)
{
    struct sh_job *job;
    int status = 0;
    pid_t pid;

    sh_jobs_init(&jobs, -1);
    pid = fork();
    if (pid == 0)
        _exit(7);
    pause_ms(50);
    CHECK(run_foreground(run_three) == 3);
    sh_jobs_reap(&jobs);
    CHECK(waitpid(pid, &status, 0) == pid && WEXITSTATUS(status) == 7);
    CHECK(!sh_jobs_record_status(&jobs, pid, status));

    /* A status collected by the caller can be handed over. */
    job = start_one("handed", false, run_three);
    CHECK(waitpid(job->pgid, &status, 0) == job->pgid);
    CHECK(sh_jobs_record_status(&jobs, job->pgid, status) && sh_job_status(job) == 3);
    CHECK(!sh_jobs_record_status(&jobs, job->pgid, status));

    /* A stolen one must not hang the wait. */
    job = start_one("stolen", true, run_true);
    CHECK(waitpid(job->pgid, &status, 0) == job->pgid);
    CHECK(sh_job_foreground(&jobs, job, false) == 127);
    sh_jobs_destroy(&jobs);
}

static void test_registry(void)
{
    static const struct {
        const char *spec;
        int id; /* 0 is none, -1 ambiguous. */
    } specs[] = {
        {NULL, 2}, {"%", 2}, {"%%", 2}, {"%+", 2}, {"%-", 3}, {"%1", 1},
        {"%01", 1}, {"%4", 0}, {"%99999999999", 0}, {"%be", 2}, {"%a", -1},
        {"%alpha t", 3}, {"%?two", 3}, {"%?a", -1}, {"%zz", 0}, {"1", 0},
    };
    struct sh_job *job[4];
    struct sh_job *found;
    struct sh_job *empty;
    enum sh_job_format pgid = SH_JOB_PGID;
    enum sh_job_format full = SH_JOB_LONG;
    char expected[64];

    sh_jobs_init(&jobs, -1);
    CHECK(sh_jobs_find(&jobs, NULL, &found) == SH_JOB_NONE && !found);
    job[1] = start_one("alpha one", false, run_forever);
    job[2] = start_one("beta", false, run_forever);
    job[3] = start_one("alpha two", false, run_forever);
    for (int i = 1; i <= 3; i++)
        CHECK(sh_job_background(&jobs, job[i], false) == 0 && job[i]->id == i);
    CHECK(sh_job_signal(job[2], SIGSTOP) == 0 && reaches(job[2], SH_JOB_STOPPED));
    CHECK(prints(NULL, &brief, "[1]   Running alpha one\n"
        "[2] + Stopped (SIGSTOP) beta\n[3] - Running alpha two\n"));

    empty = sh_job_new(&jobs, "empty", 1);
    CHECK(empty && empty->id == 4);
    for (size_t i = 0; i < sizeof specs / sizeof *specs; i++) {
        enum sh_job_lookup result = sh_jobs_find(&jobs, specs[i].spec, &found);
        int id = result == SH_JOB_AMBIGUOUS ? -1 : found ? found->id : 0;

        check(id == specs[i].id, specs[i].spec ? specs[i].spec : "null spec",
            __LINE__);
        check((result == SH_JOB_FOUND) == (found != NULL), "lookup", __LINE__);
    }
    sh_job_discard(&jobs, empty);

    snprintf(expected, sizeof expected, "%ld\n", (long)job[3]->pgid);
    CHECK(prints(job[3], &pgid, expected));
    snprintf(expected, sizeof expected, "[3] - %ld Running alpha two\n",
        (long)job[3]->pgid);
    CHECK(prints(job[3], &full, expected));

    CHECK(sh_job_signal(job[1], SIGKILL) == 0 && reaches(job[1], SH_JOB_DONE));
    sh_jobs_notify(&jobs, NULL);
    CHECK(jobs.first == job[2]);
    empty = sh_job_new(&jobs, "next", 0);
    CHECK(empty && empty->id == 4 && !sh_job_add(empty, 1));
    CHECK(!sh_job_new(&jobs, "huge", (size_t)-1 / 2));
    sh_job_signal(job[2], SIGKILL);
    sh_job_signal(job[3], SIGKILL);
    sh_jobs_destroy(&jobs);
    CHECK(!jobs.first);
    sh_jobs_destroy(&jobs);
}

/* Terminal cases. Standard input is the PTY. */

static bool owns_terminal(void)
{
    return tcgetpgrp(STDIN_FILENO) == getpgrp();
}

static bool echoes(void)
{
    struct termios modes;

    return tcgetattr(STDIN_FILENO, &modes) == 0 && (modes.c_lflag & ECHO);
}

static void echo_off(void)
{
    struct termios modes;

    tcgetattr(STDIN_FILENO, &modes);
    modes.c_lflag &= ~(tcflag_t)(ECHO | ICANON);
    tcsetattr(STDIN_FILENO, TCSANOW, &modes);
}

static void type(const char *keys)
{
    if (write(keyboard, keys, strlen(keys)) < 0)
        _exit(98);
}

static bool default_action(int signal)
{
    struct sigaction action;

    return sigaction(signal, NULL, &action) == 0
        && action.sa_handler == SIG_DFL;
}

static int run_inspect(void)
{
    bool signals = default_action(SIGINT) && default_action(SIGQUIT)
        && default_action(SIGTSTP) && default_action(SIGTTIN)
        && default_action(SIGTTOU);

    return !signals * 1 + !owns_terminal() * 2 + (getpgrp() == getppid()) * 4;
}

static int run_inspect_second(void)
{
    return run_inspect() + (getpgrp() == getpid()) * 8;
}

static int run_interrupted(void)
{
    type("\003");
    return run_forever();
}

/* Change the modes, get suspended, and expect them back when resumed. */
static int run_suspended(void)
{
    echo_off();
    type("\032");
    while (default_action(SIGCONT) && echoes())
        pause_ms(1);
    /* The key stops us here; only a resume lets time pass. */
    pause_ms(300);
    return owns_terminal() && !echoes() ? 5 : 6;
}

/* A key does nothing to a process that still ignores it, as the shell does. */
static int ready[2];

static int run_ready(void)
{
    if (write(ready[1], "", 1) != 1)
        return 98;
    return run_forever();
}

static int run_suspended_when_ready(void)
{
    char byte;

    if (read(ready[0], &byte, 1) != 1)
        return 98;
    return run_suspended();
}

static int run_read(void)
{
    char buffer[16];
    ssize_t length;

    /* macOS interrupts the read when a stopped reader is continued. */
    do {
        length = read(STDIN_FILENO, buffer, sizeof buffer);
    } while (length < 0 && errno == EINTR);
    return length == 3 && memcmp(buffer, "ok\n", 3) == 0 ? 4 : 9;
}

static int run_raw_crash(void)
{
    echo_off();
    raise(SIGKILL);
    return 0;
}

static int run_raw_exit(void)
{
    echo_off();
    return 0;
}

static bool shell_restored(void)
{
    return owns_terminal() && echoes() && getpgrp() == getpid();
}

static bool settings_kept(void)
{
    struct termios modes;
    bool kept = owns_terminal() && !echoes() && getpgrp() == getpid();

    if (tcgetattr(STDIN_FILENO, &modes) < 0)
        return false;
    modes.c_lflag |= ECHO | ICANON;
    return tcsetattr(STDIN_FILENO, TCSANOW, &modes) == 0 && kept;
}

static void test_foreground(void)
{
    int (*const pair[])(void) = {run_inspect, run_inspect_second};

    CHECK(sh_jobs_init(&jobs, STDIN_FILENO) && shell_restored());
    CHECK(!default_action(SIGTSTP) && !default_action(SIGTTOU));
    CHECK(run_foreground(run_inspect) == 0 && shell_restored());
    CHECK(sh_job_foreground(&jobs, start("p", true, 2, pair), false) == 0);
    CHECK(run_foreground(run_interrupted) == 128 + SIGINT && shell_restored());
    CHECK(run_foreground(run_raw_crash) == 128 + SIGKILL && shell_restored());
    CHECK(run_foreground(run_raw_exit) == 0 && settings_kept());
    CHECK(!jobs.first);
    sh_jobs_destroy(&jobs);
    CHECK(default_action(SIGTSTP) && default_action(SIGTTOU) && owns_terminal());
}

static void test_suspend(void)
{
    int (*const pair[])(void) = {run_ready, run_suspended_when_ready};
    struct sh_job *job;

    CHECK(sh_jobs_init(&jobs, STDIN_FILENO));
    CHECK(sh_job_foreground(&jobs, start_one("edit", true, run_suspended),
        false) == 128 + SIGTSTP);
    CHECK(shell_restored());
    CHECK(prints(NULL, NULL, "[1] + Stopped (SIGTSTP) edit\n"));
    CHECK(sh_jobs_find(&jobs, "%+", &job) == SH_JOB_FOUND);
    if (!job)
        return;
    CHECK(sh_job_foreground(&jobs, job, true) == 5 && settings_kept());
    CHECK(!jobs.first);

    /* Every process of the group stops and is killed together. */
    if (pipe(ready) < 0)
        _exit(98);
    job = start("a | b", true, 2, pair);
    close(ready[0]);
    close(ready[1]);
    CHECK(sh_job_foreground(&jobs, job, false) == 128 + SIGTSTP);
    CHECK(job->processes[0].state == SH_JOB_STOPPED && shell_restored());
    CHECK(sh_job_signal(job, SIGKILL) == 0 && reaches(job, SH_JOB_DONE));
    CHECK(sh_job_foreground(&jobs, job, true) == 128 + SIGKILL);
    CHECK(shell_restored() && !jobs.first);
}

static void test_background_terminal(void)
{
    struct sh_job *job;

    CHECK(sh_jobs_init(&jobs, STDIN_FILENO));
    /* The caller's part: ^C at the prompt must not end the shell. */
    sigaction(SIGINT, &(struct sigaction){.sa_handler = SIG_IGN}, NULL);
    job = start_one("reader", false, run_read);
    CHECK(sh_job_background(&jobs, job, false) == 0);
    CHECK(reaches(job, SH_JOB_STOPPED) && shell_restored());
    CHECK(prints(NULL, NULL, "[1] + Stopped (SIGTTIN) reader\n"));

    /* Continued in the background, it runs into the same stop again. */
    CHECK(sh_job_background(&jobs, job, true) == 0);
    CHECK(sh_job_state(job) == SH_JOB_RUNNING);
    CHECK(reaches(job, SH_JOB_STOPPED));
    pause_ms(20);
    sh_jobs_reap(&jobs);
    CHECK(sh_job_state(job) == SH_JOB_STOPPED);

    type("ok\n");
    CHECK(sh_job_foreground(&jobs, job, true) == 4 && shell_restored());

    /* fg of a job that is running rather than stopped. */
    job = start_one("inspect", false, run_forever);
    CHECK(sh_job_background(&jobs, job, false) == 0);
    type("\003");
    pause_ms(50);
    sh_jobs_reap(&jobs);
    CHECK(sh_job_state(job) == SH_JOB_RUNNING);
    CHECK(sh_job_signal(job, SIGINT) == 0);
    CHECK(sh_job_foreground(&jobs, job, true) == 128 + SIGINT);
    CHECK(shell_restored() && !jobs.first);
}

/* Processes that exit at once race every setpgid and tcsetpgrp. */
static void test_fast_exits(void)
{
    int (*const list[])(void) = {run_true, run_true, run_three};

    CHECK(sh_jobs_init(&jobs, STDIN_FILENO));
    for (int i = 0; i < 200 && !failed; i++) {
        struct sh_job *job = start("fast", i % 2 == 0, 3, list);

        if (i % 2 == 0) {
            CHECK(sh_job_foreground(&jobs, job, false) == 3);
        } else {
            CHECK(sh_job_background(&jobs, job, false) == 0);
            CHECK(reaches(job, SH_JOB_DONE) && sh_job_status(job) == 3);
            sh_jobs_notify(&jobs, NULL);
        }
        CHECK(shell_restored() && !jobs.first);
    }
}

/* A shell started in the background waits for its turn, then cleans up. */
static void test_nested_shell(void)
{
    int status = 0;
    pid_t pid;

    CHECK(sh_jobs_init(&jobs, STDIN_FILENO));
    pid = fork();
    if (pid == 0) {
        struct sh_job group = {.pgid = 0};
        pid_t pgid;

        sh_jobs_set_up_child(&jobs, &group, false);
        sh_jobs_destroy(&jobs);
        pgid = getpgrp();
        CHECK(sh_jobs_init(&jobs, STDIN_FILENO) && owns_terminal());
        CHECK(run_foreground(run_inspect) == 0);
        sh_jobs_destroy(&jobs);
        CHECK(getpgrp() == pgid && owns_terminal());
        _exit(failed);
    }
    CHECK(waitpid(pid, &status, WUNTRACED) == pid && WIFSTOPPED(status));
    CHECK(tcsetpgrp(STDIN_FILENO, pid) == 0 && kill(pid, SIGCONT) == 0);
    CHECK(waitpid(pid, &status, 0) == pid && status == 0);
    CHECK(tcsetpgrp(STDIN_FILENO, getpgrp()) == 0);

    /* Without a terminal the registry still works. */
    sh_jobs_destroy(&jobs);
    pid = open("/dev/null", O_RDWR);
    CHECK(!sh_jobs_init(&jobs, pid) && !jobs.control);
    CHECK(default_action(SIGTTIN) && run_foreground(run_three) == 3);
}

static void enter_case(void (*test)(void), int master)
{
    static const int signals[] = {SIGINT, SIGQUIT, SIGTSTP, SIGTTIN, SIGTTOU};

    /* The test itself may have been started with some of these ignored. */
    for (size_t i = 0; i < sizeof signals / sizeof *signals; i++)
        sigaction(signals[i], &(struct sigaction){.sa_handler = SIG_DFL}, NULL);
    alarm(TIME_LIMIT);
    if (master >= 0) {
        int slave;

        setsid();
        slave = open(ptsname(master), O_RDWR);
        if (slave < 0 || ioctl(slave, TIOCSCTTY, 0) < 0
            || dup2(slave, 0) < 0 || dup2(slave, 1) < 0 || dup2(slave, 2) < 0)
            _exit(97);
        close(slave);
        keyboard = master;
    }
    test();
    sh_jobs_destroy(&jobs);
    exit(failed);
}

static bool run_case(const char *name, void (*test)(void), bool terminal)
{
    int master = -1;
    int status = 0;
    pid_t pid;

    if (terminal) {
        master = posix_openpt(O_RDWR | O_NOCTTY);
        if (master < 0 || grantpt(master) < 0 || unlockpt(master) < 0) {
            perror("pty");
            return false;
        }
    }
    fflush(NULL);
    pid = fork();
    if (pid == 0)
        enter_case(test, master);
    /* Unread output would block the shell when it restores its modes. */
    while (waitpid(pid, &status, WNOHANG) == 0) {
        struct pollfd input = {.fd = master, .events = POLLIN};
        char buffer[512];

        if (poll(&input, 1, 10) > 0 && (input.revents & POLLIN)
            && read(master, buffer, sizeof buffer) < 0)
            pause_ms(10);
    }
    if (master >= 0)
        close(master);
    if (status != 0)
        fprintf(stderr, "FAIL %s (wait status %d)\n", name, status);
    return status == 0;
}

int main(void)
{
    static const struct {
        const char *name;
        void (*run)(void);
        bool terminal;
    } cases[] = {
        {"statuses", test_statuses, false},
        {"background", test_background, false},
        {"foreign children", test_foreign_children, false},
        {"registry", test_registry, false},
        {"foreground", test_foreground, true},
        {"suspend", test_suspend, true},
        {"background terminal", test_background_terminal, true},
        {"fast exits", test_fast_exits, true},
        {"nested shell", test_nested_shell, true},
    };
    size_t total = sizeof cases / sizeof *cases;
    size_t passed = 0;

    report_fd = fcntl(STDERR_FILENO, F_DUPFD_CLOEXEC, 30);
    if (report_fd < 0)
        return 1;
    for (size_t i = 0; i < total; i++)
        passed += run_case(cases[i].name, cases[i].run, cases[i].terminal);
    printf("jobs: %zu/%zu cases passed\n", passed, total);
    return passed != total;
}
