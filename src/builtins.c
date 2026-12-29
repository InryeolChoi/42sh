#include "builtins.h"
#include "alias.h"
#include "command.h"
#include "compound.h"
#include "hash.h"
#include "script.h"
#include "test_builtin.h"
#include "jobs.h"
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

static const char *lookup(const struct sh_state *state, const char *name)
{
    const struct sh_var *var = sh_var_find(state, name);

    return var && var->has_value ? var->value : NULL;
}

static int diagnostic(const char *name, const char *message)
{
    fprintf(stderr, "42sh: %s: %s\n", name, message);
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
        diagnostic("exit", "numeric argument required");
        state->exit_requested = true;
        return 2;
    }
    if (argv[2]) {
        diagnostic("exit", "too many arguments");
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

static char *logical_current(const struct sh_state *state)
{
    const char *pwd = lookup(state, "PWD");
    struct stat named;
    struct stat actual;

    if (pwd && *pwd == '/' && stat(pwd, &named) == 0 && stat(".", &actual) == 0
        && named.st_dev == actual.st_dev && named.st_ino == actual.st_ino)
        return strdup(pwd);
    return current_directory();
}

/* Returns false only when memory runs out. If the current directory cannot
   be determined (for example, it was removed), PWD is left unset and the
   shell carries on. */
bool sh_init_pwd(struct sh_state *state)
{
    char *path;
    bool ok;

    errno = 0;
    path = logical_current(state);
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

static bool normalize(char *path)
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

static char *cd_attempt(const char *old_path, const char *target, bool physical)
{
    char *resolved = physical || !old_path ? strdup(target)
        : join_path(old_path, strlen(old_path), target);

    if (!resolved)
        return NULL;
    if ((!physical && resolved[0] == '/' && !normalize(resolved)) || chdir(resolved) != 0) {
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
    const char *search = lookup(state, "CDPATH");

    while (search && search_cdpath(target)) {
        const char *colon = strchr(search, ':');
        size_t length = colon ? (size_t)(colon - search) : strlen(search);
        char *candidate = join_path(search, length, target);
        char *new_path;

        if (!candidate)
            return NULL;
        new_path = cd_attempt(old_path, candidate, physical);
        free(candidate);
        if (new_path) {
            *print_path = *print_path || length != 0;
            return new_path;
        }
        search = colon ? colon + 1 : NULL;
    }
    return cd_attempt(old_path, target, physical);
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
                diagnostic("pwd", "usage: pwd [-LP]");
                return 2;
            }
            physical = argv[i][j] == 'P';
        }
        i++;
    }
    path = physical ? current_directory() : logical_current(state);
    if (!path)
        return diagnostic("pwd", strerror(errno));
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
                return diagnostic("cd", "invalid option");
            physical = argv[i][j] == 'P';
        }
        i++;
    }
    if (argv[i] && argv[i + 1])
        return diagnostic("cd", "too many arguments");
    print_path = argv[i] && strcmp(argv[i], "-") == 0;
    target = argv[i] && !print_path ? argv[i] : lookup(state, print_path ? "OLDPWD" : "HOME");
    if (!target || !*target)
        return diagnostic("cd", print_path ? "OLDPWD is not set" : "HOME is not set");
    old_path = logical_current(state);
    new_path = change_directory(state, old_path, target, physical, &print_path);
    if (!new_path) {
        status = diagnostic("cd", strerror(errno));
    } else {
        if (old_path && !sh_var_set(state, "OLDPWD", old_path, true))
            status = 1;
        if (!sh_var_writable(state, "PWD") || !sh_var_set(state, "PWD", new_path, true))
            status = 1;
        if (print_path && dprintf(STDOUT_FILENO, "%s\n", new_path) < 0)
            status = 1;
    }
    free(old_path);
    free(new_path);
    return status;
}

static int name_order(const void *left, const void *right)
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

/* The variables with an attribute, as commands that give it again, or all. */
enum listing { ALL, EXPORTED, READONLY };

static int list_variables(const struct sh_state *state, enum listing wanted)
{
    size_t count = 0;
    size_t i = 0;
    const struct sh_var *var;
    const struct sh_var **sorted;
    const char *command = wanted == EXPORTED ? "export " : wanted == READONLY ? "readonly " : "";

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
    qsort(sorted, count, sizeof(*sorted), name_order);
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

/*
 * The options are the two editing modes, and one of them is always on. Other
 * operands become the positional parameters.
 */
static int set_builtin(struct sh_state *state, char *const argv[])
{
    bool vi = sh_editor_is_vi();
    bool on;

    if (!argv[1])
        return list_variables(state, ALL);
    if (strcmp(argv[1], "--") == 0 || (*argv[1] != '-' && *argv[1] != '+')) {
        if (sh_params_set(&state->params, argv + 1 + (*argv[1] == '-')))
            return 0;
        return diagnostic("set", "out of memory");
    }
    if (strcmp(argv[1], "-o") != 0 && strcmp(argv[1], "+o") != 0) {
        fputs("usage: set [-o|+o [vi|emacs|readline]]\n"
              "       set [--] [argument ...]\n", stderr);
        return 2 | SH_SPECIAL_ERROR;
    }
    on = argv[1][0] == '-';
    if (!argv[2]) {
        int written = on
            ? dprintf(STDOUT_FILENO, "emacs\t%s\nvi\t%s\n", vi ? "off" : "on", vi ? "on" : "off")
            : dprintf(STDOUT_FILENO, "set %co emacs\nset %co vi\n", vi ? '+' : '-', vi ? '-' : '+');

        return written < 0 ? diagnostic("set", strerror(errno)) : 0;
    }
    for (size_t i = 2; argv[i]; i++) {
        bool named_vi = strcmp(argv[i], "vi") == 0;

        if (!named_vi && strcmp(argv[i], "emacs") != 0 && strcmp(argv[i], "readline") != 0) {
            fprintf(stderr, "42sh: set: %s: unknown option\n", argv[i]);
            return 2 | SH_SPECIAL_ERROR;
        }
        sh_editor_set_vi(named_vi == on);
    }
    return 0;
}

/* export and readonly */
static int declare_builtin(struct sh_state *state, char *const argv[])
{
    bool export = strcmp(argv[0], "export") == 0;
    size_t first = 1;
    int status = 0;

    if (!argv[1] || (strcmp(argv[1], "-p") == 0 && !argv[2]))
        return list_variables(state, export ? EXPORTED : READONLY);
    if (strcmp(argv[1], "--") == 0)
        first++;
    for (size_t i = first; argv[i]; i++) {
        const char *equals = strchr(argv[i], '=');
        char *name = equals ? strndup(argv[i], (size_t)(equals - argv[i])) : strdup(argv[i]);

        if (!name)
            status = diagnostic(argv[0], "out of memory");
        else if (!sh_name_valid(name))
            status = diagnostic(argv[0], "invalid name") | SH_SPECIAL_ERROR;
        else if (equals && !sh_var_writable(state, name))
            status = 1 | SH_SPECIAL_ERROR;
        else if ((equals && !sh_var_set(state, name, equals + 1, false))
            || !(export ? sh_var_export(state, name) : sh_var_lock(state, name)))
            status = diagnostic(argv[0], "out of memory");
        free(name);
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
    for (; argv[i]; i++) {
        if (functions)
            sh_function_unset(argv[i]);
        else if (sh_name_valid(argv[i]) && sh_var_writable(state, argv[i]))
            sh_var_unset(state, argv[i]);
        else if (sh_name_valid(argv[i]))
            status = 1 | SH_SPECIAL_ERROR;
        else
            status = diagnostic("unset", "invalid name");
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

/*
 * Wait for one operand of wait. Zero with its *status, or the signal that told
 * the shell to stop waiting.
 */
static int wait_operand(struct sh_jobs *jobs, const char *operand,
                        const struct sh_jobs_watch *watch, int *status)
{
    struct sh_job *job;
    pid_t pid;
    int signal;

    if (operand[0] == '%') {
        if (sh_jobs_find(jobs, operand, &job) == SH_JOB_FOUND)
            return sh_jobs_wait_job(jobs, job, watch, status);
        diagnostic("wait", "no such job");
        *status = 127;
        return 0;
    }
    if (!parse_pid(operand, &pid)) {
        diagnostic("wait", "invalid process id");
        *status = 1;
        return 0;
    }
    errno = 0;
    signal = sh_jobs_wait_pid(jobs, pid, watch, status);
    if (!signal && *status == 127 && errno == ECHILD)
        diagnostic("wait", "not a child of this shell");
    return signal;
}

static int wait_builtin(struct sh_state *state, char *const argv[])
{
    struct sh_jobs_watch watch;
    int status = 0;
    int signal = 0;

    if (!state->jobs)
        return 0;
    state->jobs->traps = sh_trap_watched();
    sh_jobs_watch_begin(state->jobs, &watch);
    /* Ctrl-C may have come just before the watch began. */
    if (sh_editor_take_interrupt())
        signal = SIGINT;
    else if (!argv[1])
        signal = sh_jobs_wait_all(state->jobs, &watch);
    for (size_t i = 1; argv[i] && !signal; i++)
        signal = wait_operand(state->jobs, argv[i], &watch, &status);
    sh_jobs_watch_end(&watch);
    state->jobs->traps = NULL;
    if (!signal)
        return status;
    /* Its action comes next, and then the command behind this. */
    if (sh_trap_is_set(signal))
        return 128 + signal;
    /* It ends the list or loop around this, as with any other command. */
    state->jobs->interruption = signal;
    fputc('\n', stderr);
    return 128 + signal;
}

static int job_lookup(struct sh_jobs *jobs, const char *name, const char *spec,
                      struct sh_job **job)
{
    enum sh_job_lookup result = sh_jobs_find(jobs, spec, job);

    if (result == SH_JOB_FOUND)
        return 0;
    return diagnostic(name, result == SH_JOB_AMBIGUOUS ? "ambiguous job" : "job not found");
}

static int jobs_builtin(struct sh_state *state, char *const argv[])
{
    size_t first = 1;
    enum sh_job_format format = SH_JOB_SHORT;

    if (!state->jobs)
        return 0;
    while (argv[first] && argv[first][0] == '-') {
        const char *option = argv[first++];

        if (strcmp(option, "--") == 0)
            break;
        if (strcmp(option, "-l") == 0)
            format = SH_JOB_LONG;
        else if (strcmp(option, "-p") == 0)
            format = SH_JOB_PGID;
        else
            return diagnostic("jobs", "invalid option");
    }
    sh_jobs_reap(state->jobs);
    if (!argv[first]) {
        sh_jobs_print(state->jobs, NULL, format, stdout);
        return 0;
    }
    for (size_t i = first; argv[i]; i++) {
        struct sh_job *job;

        if (job_lookup(state->jobs, "jobs", argv[i], &job) != 0)
            return 1;
        sh_jobs_print(state->jobs, job, format, stdout);
    }
    return 0;
}

static int resume_job(struct sh_state *state, bool foreground, char *const argv[])
{
    const char *name = foreground ? "fg" : "bg";
    size_t first = argv[1] && strcmp(argv[1], "--") == 0 ? 2 : 1;
    int status = 0;

    if (!state->jobs || !state->jobs->control)
        return diagnostic(name, "no job control");
    sh_jobs_reap(state->jobs);
    do {
        struct sh_job *job;

        if (job_lookup(state->jobs, name, argv[first], &job) != 0)
            return 1;
        if (foreground) {
            if (argv[first] && argv[first + 1])
                return diagnostic(name, "too many operands");
            dprintf(STDERR_FILENO, "%s\n", job->command);
            return sh_job_foreground(state->jobs, job, true);
        }
        if (sh_job_background(state->jobs, job, true) != 0)
            status = 1;
        else
            dprintf(STDERR_FILENO, "[%d] %s\n", job->id, job->command);
    } while (argv[first] && argv[++first]);
    return status;
}

/* Run the text of an fc command in this shell, while fc itself is running. */
static int run_history(struct sh_state *state, const char *source)
{
    const char *line = state->command_line;
    size_t begin = state->command_begin;
    size_t end = state->command_end;
    bool in_place = state->exec_in_place;

    /* fc may be all that is left to do here, but its commands are more. */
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
    static const char *const names[] = {":", "cd", "echo", "exit", "export", "set", "type", "unset", "jobs", "fg", "bg", "test", "wait", "fc", "alias", "unalias", "hash", "break", "continue", "return", "shift", "read", "getopts", ".", "command", "eval", "exec", "readonly", "trap", "kill", "pwd", "true", "false", "umask", "times", "ulimit", NULL};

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
        return declare_builtin(state, argv);
    if (strcmp(argv[0], "set") == 0)
        return set_builtin(state, argv);
    if (strcmp(argv[0], "type") == 0)
        return sh_type_builtin(state, argv);
    if (strcmp(argv[0], "jobs") == 0)
        return jobs_builtin(state, argv);
    if (strcmp(argv[0], "fg") == 0 || strcmp(argv[0], "bg") == 0)
        return resume_job(state, strcmp(argv[0], "fg") == 0, argv);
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
        return sh_history_fc(state, argv, run_history);
    return unset_builtin(state, argv);
}
