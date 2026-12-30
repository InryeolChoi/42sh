#include "builtins.h"
#include "alias.h"
#include "command.h"
#include "compound.h"
#include "hash.h"
#include "script.h"
#include "test_builtin.h"
#include "jobs.h"
#include "options.h"
#include "kill.h"
#include "trap.h"
#include "editor.h"
#include "function.h"
#include "input_builtins.h"
#include "sh_history.h"
#include "sysbuiltins.h"

#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int print_error(const char *name, const char *message)
{
    fprintf(stderr, "42sh: %s: %s\n", name, message);
    return 1;
}

static int print_usage_error(const char *name, const char *message)
{
    print_error(name, message);
    return 2;
}

size_t sh_first_operand(char *const argv[])
{
    if (argv[1] && strcmp(argv[1], "--") == 0)
        return 2;
    return 1;
}

static int echo_builtin(char *const argv[])
{
    size_t i = 1;
    bool newline = true;

    while (argv[i] && argv[i][0] == '-' && argv[i][1] == 'n'
        && argv[i][1 + strspn(argv[i] + 1, "n")] == '\0') {
        newline = false;
        i++;
    }
    while (argv[i]) {
        if (dprintf(STDOUT_FILENO, "%s", argv[i]) < 0)
            return 1;
        if (argv[++i] && dprintf(STDOUT_FILENO, " ") < 0)
            return 1;
    }
    return newline && dprintf(STDOUT_FILENO, "\n") < 0;
}

static int exit_builtin(struct sh_state *state, char *const argv[])
{
    char *end;
    intmax_t value;

    if (state->interactive && state->jobs && sh_jobs_have_stopped(state->jobs)
        && !state->exit_warning) {
        fputs("42sh: there are stopped jobs\n", stderr);
        state->exit_warning = true;
        return 1;
    }
    state->exit_warning = false;
    if (argv[1] && strcmp(argv[1], "--") == 0)
        argv++;
    if (!argv[1]) {
        state->exit_requested = true;
        return state->last_status;
    }
    errno = 0;
    value = strtoimax(argv[1], &end, 10);
    if (errno == ERANGE || end == argv[1] || *end != '\0') {
        print_error("exit", "numeric argument required");
        state->exit_requested = true;
        return 2;
    }
    if (argv[2]) {
        print_error("exit", "too many arguments");
        if (!state->interactive)
            state->exit_requested = true;
        return 1;
    }
    state->exit_requested = true;
    return (int)(((uintmax_t)value) & UINTMAX_C(255));
}

static char *current_directory(void)
{
    size_t capacity = 256;

    while (capacity <= SIZE_MAX / 2) {
        char *path = malloc(capacity);
        int failure;

        if (!path)
            return NULL;
        if (getcwd(path, capacity))
            return path;
        failure = errno;
        free(path);
        if (failure != ERANGE) {
            errno = failure;
            return NULL;
        }
        capacity *= 2;
    }
    errno = ENOMEM;
    return NULL;
}

static char *logical_current_directory(const struct sh_state *state)
{
    const char *pwd = sh_var_value(state, "PWD", NULL);
    struct stat named;
    struct stat actual;

    if (pwd && *pwd == '/' && stat(pwd, &named) == 0 && stat(".", &actual) == 0
        && named.st_dev == actual.st_dev && named.st_ino == actual.st_ino)
        return strdup(pwd);
    return current_directory();
}

bool sh_init_pwd(struct sh_state *state)
{
    char *path;
    bool ok;

    errno = 0;
    path = logical_current_directory(state);
    if (!path)
        return errno != ENOMEM;
    ok = sh_var_set(state, "PWD", path, true);
    free(path);
    return ok;
}

static char *join_path(const char *prefix, size_t length, const char *suffix)
{
    size_t suffix_length = strlen(suffix);
    char *full;

    if (length == 0 || suffix[0] == '/')
        return strdup(suffix);
    if (length > SIZE_MAX - suffix_length || length + suffix_length > SIZE_MAX - 2) {
        errno = ENOMEM;
        return NULL;
    }
    full = malloc(length + suffix_length + 2);
    if (full) {
        memcpy(full, prefix, length);
        full[length] = '/';
        memcpy(full + length + 1, suffix, suffix_length + 1);
    }
    return full;
}

static bool remove_dot_components(char *path)
{
    char *read = path + 1;
    char *write = path + 1;

    while (*read) {
        size_t size;

        if (*read == '/') {
            read++;
            continue;
        }
        size = strcspn(read, "/");
        if (size == 2 && read[0] == '.' && read[1] == '.') {
            struct stat info;
            char saved = *write;

            *write = '\0';
            if (stat(path, &info) != 0)
                return false;
            if (!S_ISDIR(info.st_mode)) {
                errno = ENOTDIR;
                return false;
            }
            *write = saved;
            while (write > path + 1 && write[-1] != '/')
                write--;
            if (write > path + 1)
                write--;
        } else if (!(size == 1 && *read == '.')) {
            if (write > path + 1)
                *write++ = '/';
            memmove(write, read, size);
            write += size;
        }
        read += size;
    }
    *write = '\0';
    return true;
}

static char *try_change_directory(const char *old_path, const char *target, bool physical)
{
    char *resolved;

    if (physical || !old_path)
        resolved = strdup(target);
    else
        resolved = join_path(old_path, strlen(old_path), target);
    if (!resolved)
        return NULL;
    if ((!physical && resolved[0] == '/' && !remove_dot_components(resolved))
        || chdir(resolved) != 0) {
        int error = errno;

        free(resolved);
        errno = error;
        return NULL;
    }
    if (!physical && resolved[0] == '/')
        return resolved;
    free(resolved);
    return current_directory();
}

static bool search_cdpath(const char *target)
{
    return target[0] != '/' && strcmp(target, ".") != 0 && strcmp(target, "..") != 0
        && strncmp(target, "./", 2) != 0 && strncmp(target, "../", 3) != 0;
}

static char *change_directory(const struct sh_state *state, const char *old_path,
                              const char *target, bool physical, bool *print_path)
{
    const char *search = sh_var_value(state, "CDPATH", NULL);

    while (search && search_cdpath(target)) {
        size_t length = strcspn(search, ":");
        char *candidate = join_path(search, length, target);
        char *new_path;

        if (!candidate)
            return NULL;
        new_path = try_change_directory(old_path, candidate, physical);
        free(candidate);
        if (new_path) {
            *print_path = *print_path || length != 0;
            return new_path;
        }
        search += length;
        if (*search == '\0')
            break;
        search++;
    }
    return try_change_directory(old_path, target, physical);
}

static int pwd_builtin(const struct sh_state *state, char *const argv[])
{
    bool physical = false;
    size_t i = 1;
    char *path;
    int status = 0;

    while (argv[i] && argv[i][0] == '-' && argv[i][1]) {
        if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        }
        for (size_t j = 1; argv[i][j]; j++) {
            if (argv[i][j] != 'L' && argv[i][j] != 'P') {
                print_error("pwd", "usage: pwd [-LP]");
                return 2;
            }
            physical = argv[i][j] == 'P';
        }
        i++;
    }
    if (physical)
        path = current_directory();
    else
        path = logical_current_directory(state);
    if (!path)
        return print_error("pwd", strerror(errno));
    if (dprintf(STDOUT_FILENO, "%s\n", path) < 0)
        status = 1;
    free(path);
    return status;
}

static int cd_builtin(struct sh_state *state, char *const argv[])
{
    size_t i = 1;
    const char *target;
    bool print_path;
    bool physical = false;
    char *old_path;
    char *new_path;
    int status = 0;

    while (argv[i] && argv[i][0] == '-' && argv[i][1]) {
        if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        }
        for (size_t j = 1; argv[i][j]; j++) {
            if (argv[i][j] != 'L' && argv[i][j] != 'P')
                return print_usage_error("cd", "invalid option");
            physical = argv[i][j] == 'P';
        }
        i++;
    }
    if (argv[i] && argv[i + 1])
        return print_usage_error("cd", "too many arguments");
    print_path = argv[i] && strcmp(argv[i], "-") == 0;
    if (print_path) {
        target = sh_var_value(state, "OLDPWD", "");
        if (!*target)
            return print_error("cd", "OLDPWD is not set");
    } else if (argv[i]) {
        target = argv[i];
        if (!*target)
            return print_error("cd", "HOME is not set");
    } else {
        target = sh_var_value(state, "HOME", "");
        if (!*target)
            return print_error("cd", "HOME is not set");
    }
    old_path = logical_current_directory(state);
    new_path = change_directory(state, old_path, target, physical, &print_path);
    if (!new_path) {
        fprintf(stderr, "42sh: cd: %s: %s\n", target, strerror(errno));
        status = 1;
    } else {
        if (old_path && !sh_var_set(state, "OLDPWD", old_path, true))
            status = 1;
        if (!sh_var_is_writable(state, "PWD") || !sh_var_set(state, "PWD", new_path, true))
            status = 1;
        if (print_path && dprintf(STDOUT_FILENO, "%s\n", new_path) < 0)
            status = 1;
    }
    free(old_path);
    free(new_path);
    return status;
}

static int compare_variable_names(const void *left, const void *right)
{
    const struct sh_var *const *a = left;
    const struct sh_var *const *b = right;

    return strcmp((*a)->name, (*b)->name);
}

bool sh_print_quoted(const char *value)
{
    if (dprintf(STDOUT_FILENO, "'") < 0)
        return false;
    while (*value) {
        if (*value == '\'') {
            if (dprintf(STDOUT_FILENO, "'\\''") < 0)
                return false;
        } else if (dprintf(STDOUT_FILENO, "%c", (unsigned char)*value) < 0) {
            return false;
        }
        value++;
    }
    return dprintf(STDOUT_FILENO, "'") >= 0;
}

enum listing { ALL, EXPORTED, READONLY };

static int list_variables(const struct sh_state *state, enum listing wanted)
{
    size_t count = 0;
    size_t i = 0;
    const struct sh_var *var;
    const struct sh_var **sorted;
    const char *command = "";

    if (wanted == EXPORTED)
        command = "export ";
    else if (wanted == READONLY)
        command = "readonly ";
    for (var = state->vars; var; var = var->next)
        count++;
    if (!count)
        return 0;
    if (count > SIZE_MAX / sizeof(*sorted))
        return 1;
    sorted = malloc(count * sizeof(*sorted));
    if (!sorted)
        return 1;
    for (var = state->vars; var; var = var->next)
        sorted[i++] = var;
    qsort(sorted, count, sizeof(*sorted), compare_variable_names);
    for (i = 0; i < count; i++) {
        bool ok;

        if ((wanted == EXPORTED && !sorted[i]->exported)
            || (wanted == READONLY && !sorted[i]->readonly)
            || (wanted == ALL && !sorted[i]->has_value))
            continue;
        if (sorted[i]->has_value)
            ok = dprintf(STDOUT_FILENO, "%s%s=", command,
                         sorted[i]->name) >= 0 && sh_print_quoted(sorted[i]->value)
                && dprintf(STDOUT_FILENO, "\n") >= 0;
        else
            ok = dprintf(STDOUT_FILENO, "%s%s\n", command, sorted[i]->name) >= 0;
        if (!ok) {
            free(sorted);
            return 1;
        }
    }
    free(sorted);
    return 0;
}

static int set_builtin(struct sh_state *state, char *const argv[])
{
    size_t used;
    bool operands;
    int status;

    if (!argv[1])
        return list_variables(state, ALL);
    status = sh_options_parse(state, argv + 1, &used, &operands, NULL);
    if (status == 2) {
        fputs("usage: set [-+abCefhmnuvx] [-+o [option]] [--] [argument ...]\n", stderr);
        return 2 | SH_SPECIAL_ERROR;
    }
    if (status != 0)
        return status;
    if ((operands || argv[1 + used]) && !sh_params_set(&state->params, argv + 1 + used))
        return print_error("set", "out of memory");
    return 0;
}

static int export_or_lock(struct sh_state *state, const char *command, const char *operand,
                          bool export)
{
    const char *equals = strchr(operand, '=');
    char *name = strndup(operand, strcspn(operand, "="));
    int status = 0;
    bool ok;

    if (!name)
        return print_error(command, "out of memory");
    if (!sh_is_valid_name(name)) {
        status = print_error(command, "invalid name") | SH_SPECIAL_ERROR;
    } else if (equals && !sh_var_is_writable(state, name)) {
        status = 1 | SH_SPECIAL_ERROR;
    } else {
        ok = !equals || sh_var_set(state, name, equals + 1, false);
        if (ok && export)
            ok = sh_var_export(state, name);
        else if (ok)
            ok = sh_var_set_readonly(state, name);
        if (!ok)
            status = print_error(command, "out of memory");
    }
    free(name);
    return status;
}

static int export_or_readonly_builtin(struct sh_state *state, char *const argv[])
{
    bool export = strcmp(argv[0], "export") == 0;
    int status = 0;

    if (!argv[1] || (strcmp(argv[1], "-p") == 0 && !argv[2])) {
        if (export)
            return list_variables(state, EXPORTED);
        return list_variables(state, READONLY);
    }
    for (size_t i = sh_first_operand(argv); argv[i]; i++) {
        int result = export_or_lock(state, argv[0], argv[i], export);

        if (result != 0)
            status = result;
    }
    return status;
}

static int unset_builtin(struct sh_state *state, char *const argv[])
{
    size_t i = 1;
    int status = 0;
    bool functions = argv[1] && strcmp(argv[1], "-f") == 0;

    if (functions || (argv[1] && strcmp(argv[1], "-v") == 0))
        i++;
    if (argv[i] && strcmp(argv[i], "--") == 0)
        i++;
    else if (argv[i] && argv[i][0] == '-' && argv[i][1])
        return print_usage_error("unset", "invalid option") | SH_SPECIAL_ERROR;
    for (; argv[i]; i++) {
        if (functions)
            sh_function_unset(argv[i]);
        else if (sh_is_valid_name(argv[i]) && sh_var_is_writable(state, argv[i]))
            sh_var_unset(state, argv[i]);
        else if (sh_is_valid_name(argv[i]))
            status = 1 | SH_SPECIAL_ERROR;
        else
            status = print_error("unset", "invalid name");
    }
    return status;
}

static bool parse_pid(const char *text, pid_t *pid)
{
    char *end;
    long value;

    if (!*text)
        return false;
    errno = 0;
    value = strtol(text, &end, 10);
    if (errno || *end || value <= 0 || value > INT_MAX)
        return false;
    *pid = (pid_t)value;
    return true;
}

static int wait_for_operand(struct sh_jobs *jobs, const char *operand,
                            const struct sh_jobs_watch *watch, int *status)
{
    struct sh_job *job;
    pid_t pid;
    int signal;

    if (operand[0] == '%') {
        if (sh_jobs_find(jobs, operand, &job) == SH_JOB_FOUND)
            return sh_jobs_wait_job(jobs, job, watch, status);
        print_error("wait", "no such job");
        *status = 127;
        return 0;
    }
    if (!parse_pid(operand, &pid)) {
        print_error("wait", "invalid process id");
        *status = 1;
        return 0;
    }
    errno = 0;
    signal = sh_jobs_wait_pid(jobs, pid, watch, status);
    if (!signal && *status == 127 && errno == ECHILD)
        print_error("wait", "not a child of this shell");
    return signal;
}

static int wait_builtin(const struct sh_state *state, char *const argv[])
{
    struct sh_jobs_watch watch;
    int status = 0;
    int signal = 0;

    if (argv[1] && strcmp(argv[1], "--") == 0)
        argv++;
    else if (argv[1] && argv[1][0] == '-')
        return print_usage_error("wait", "invalid option");
    if (!state->jobs)
        return 0;
    state->jobs->traps = sh_trap_signals_ending_wait();
    sh_jobs_watch_begin(state->jobs, &watch);
    if (sh_editor_take_interrupt())
        signal = SIGINT;
    else if (!argv[1])
        signal = sh_jobs_wait_all(state->jobs, &watch);
    for (size_t i = 1; argv[i] && !signal; i++)
        signal = wait_for_operand(state->jobs, argv[i], &watch, &status);
    sh_jobs_watch_end(&watch);
    state->jobs->traps = NULL;
    if (!signal)
        return status;
    if (sh_trap_is_set(signal))
        return 128 + signal;
    state->jobs->interruption = signal;
    fputc('\n', stderr);
    return 128 + signal;
}

static int find_job_or_report(struct sh_jobs *jobs, const char *name, const char *spec,
                              struct sh_job **job)
{
    enum sh_job_lookup result = sh_jobs_find(jobs, spec, job);

    if (result == SH_JOB_FOUND)
        return 0;
    if (result == SH_JOB_AMBIGUOUS)
        return print_error(name, "ambiguous job");
    return print_error(name, "job not found");
}

static int jobs_builtin(const struct sh_state *state, char *const argv[])
{
    size_t first = 1;
    int status = 0;
    enum sh_job_format format = SH_JOB_SHORT;
    struct sh_jobs shown;
    struct sh_jobs *jobs;

    if (!state->jobs)
        return 0;
    jobs = sh_jobs_to_show(state->jobs, &shown);
    while (argv[first] && argv[first][0] == '-') {
        const char *option = argv[first++];

        if (strcmp(option, "--") == 0)
            break;
        if (strcmp(option, "-l") == 0)
            format = SH_JOB_LONG;
        else if (strcmp(option, "-p") == 0)
            format = SH_JOB_PGID;
        else
            return print_usage_error("jobs", "invalid option");
    }
    if (jobs == state->jobs)
        sh_jobs_reap(jobs);
    if (!argv[first])
        sh_jobs_print(jobs, NULL, format, stdout);
    for (size_t i = first; argv[i]; i++) {
        struct sh_job *job;

        if (find_job_or_report(jobs, "jobs", argv[i], &job) != 0)
            status = 1;
        else
            sh_jobs_print(jobs, job, format, stdout);
    }
    if (jobs != state->jobs)
        state->jobs->inherited = jobs->first;
    return status;
}

static int fg_or_bg_builtin(struct sh_state *state, bool foreground, char *const argv[])
{
    const char *name = foreground ? "fg" : "bg";
    size_t first = sh_first_operand(argv);
    int status = 0;

    if (!state->jobs || !state->jobs->control)
        return print_error(name, "no job control");
    sh_jobs_reap(state->jobs);
    do {
        struct sh_job *job;
        bool stopped;

        if (find_job_or_report(state->jobs, name, argv[first], &job) != 0)
            return 1;
        if (foreground) {
            if (argv[first] && argv[first + 1])
                return print_error(name, "too many operands");
            dprintf(STDERR_FILENO, "%s\n", job->command);
            return sh_job_foreground(state->jobs, job, true);
        }
        stopped = sh_job_state(job) == SH_JOB_STOPPED;
        if (sh_job_background(state->jobs, job, true) != 0) {
            status = 1;
            continue;
        }
        if (stopped)
            state->last_pid = job->processes[job->count - 1].pid;
        dprintf(STDERR_FILENO, "[%d] %s\n", job->id, job->command);
    } while (argv[first] && argv[++first]);
    return status;
}

static int run_history_command(struct sh_state *state, const char *source)
{
    const char *line = state->command_line;
    size_t begin = state->command_begin;
    size_t end = state->command_end;
    bool in_place = state->exec_in_place;

    state->exec_in_place = false;
    sh_eval_text(state, source);
    state->exec_in_place = in_place;
    state->command_line = line;
    state->command_begin = begin;
    state->command_end = end;
    return state->last_status;
}

const char *const *sh_builtin_names(void)
{
    static const char *const names[] = {
        ":", "cd", "echo", "exit", "export", "set", "type", "unset", "jobs", "fg", "bg",
        "test", "wait", "fc", "alias", "unalias", "hash", "break", "continue", "return",
        "shift", "read", "getopts", ".", "command", "eval", "exec", "readonly", "trap", "kill",
        "pwd", "true", "false", "umask", "times", "ulimit", NULL,
    };

    return names;
}

bool sh_is_builtin(const char *name)
{
    for (const char *const *names = sh_builtin_names(); *names; names++) {
        if (strcmp(name, *names) == 0)
            return true;
    }
    return false;
}

int sh_run_builtin(struct sh_state *state, char *const argv[])
{
    if (strcmp(argv[0], ":") == 0 || strcmp(argv[0], "true") == 0)
        return 0;
    if (strcmp(argv[0], "false") == 0)
        return 1;
    if (strcmp(argv[0], "pwd") == 0)
        return pwd_builtin(state, argv);
    if (strcmp(argv[0], "umask") == 0)
        return sh_umask_builtin(argv);
    if (strcmp(argv[0], "ulimit") == 0)
        return sh_ulimit_builtin(argv);
    if (strcmp(argv[0], "times") == 0)
        return sh_times_builtin(argv);
    if (strcmp(argv[0], "cd") == 0)
        return cd_builtin(state, argv);
    if (strcmp(argv[0], "echo") == 0)
        return echo_builtin(argv);
    if (strcmp(argv[0], "exit") == 0)
        return exit_builtin(state, argv);
    if (strcmp(argv[0], "export") == 0 || strcmp(argv[0], "readonly") == 0)
        return export_or_readonly_builtin(state, argv);
    if (strcmp(argv[0], "set") == 0)
        return set_builtin(state, argv);
    if (strcmp(argv[0], "type") == 0)
        return sh_type_builtin(state, argv);
    if (strcmp(argv[0], "jobs") == 0)
        return jobs_builtin(state, argv);
    if (strcmp(argv[0], "fg") == 0 || strcmp(argv[0], "bg") == 0)
        return fg_or_bg_builtin(state, strcmp(argv[0], "fg") == 0, argv);
    if (strcmp(argv[0], "test") == 0)
        return sh_test_builtin(argv);
    if (strcmp(argv[0], "wait") == 0)
        return wait_builtin(state, argv);
    if (strcmp(argv[0], "alias") == 0)
        return sh_alias_builtin(argv);
    if (strcmp(argv[0], "unalias") == 0)
        return sh_unalias_builtin(argv);
    if (strcmp(argv[0], "hash") == 0)
        return sh_hash_builtin(state, argv);
    if (strcmp(argv[0], "break") == 0 || strcmp(argv[0], "continue") == 0)
        return sh_break_builtin(state, argv);
    if (strcmp(argv[0], "return") == 0)
        return sh_return_builtin(state, argv);
    if (strcmp(argv[0], "shift") == 0)
        return sh_shift_builtin(state, argv);
    if (strcmp(argv[0], ".") == 0)
        return sh_source_builtin(state, argv);
    if (strcmp(argv[0], "eval") == 0)
        return sh_eval_builtin(state, argv);
    if (strcmp(argv[0], "command") == 0)
        return sh_command_builtin(state, argv);
    if (strcmp(argv[0], "trap") == 0)
        return sh_trap_builtin(state, argv);
    if (strcmp(argv[0], "kill") == 0)
        return sh_kill_builtin(state, argv);
    if (strcmp(argv[0], "read") == 0)
        return sh_read_builtin(state, argv);
    if (strcmp(argv[0], "getopts") == 0)
        return sh_getopts_builtin(state, argv);
    if (strcmp(argv[0], "fc") == 0)
        return sh_history_fc(state, argv, run_history_command);
    return unset_builtin(state, argv);
}
