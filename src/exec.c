#include "shell.h"
#include "builtins.h"
#include "command.h"
#include "compound.h"
#include "expansion.h"
#include "function.h"
#include "hash.h"
#include "pipeline.h"
#include "jobs.h"
#include "options.h"
#include "procsub.h"
#include "redir.h"
#include "sh_history.h"
#include "trap.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static char *candidate(const char *directory, size_t len, const char *command)
{
    size_t command_len = strlen(command);
    char *path;

    if (!len)
        return strdup(command);
    if (command_len > SIZE_MAX - len || len + command_len > SIZE_MAX - 2)
        return NULL;
    path = malloc(len + command_len + 2);
    if (path) {
        memcpy(path, directory, len);
        path[len] = '/';
        memcpy(path + len + 1, command, command_len + 1);
    }
    return path;
}

static int execute_path(const char *path, char **argv, char **envp)
{
    char sample[256];
    ssize_t length;
    int fd;
    char **fallback;
    size_t argc = 0;
    int failure;

    execve(path, argv, envp);
    if (errno != ENOEXEC)
        return errno;
    fd = open(path, O_RDONLY);
    if (fd < 0)
        return errno;
    do {
        length = read(fd, sample, sizeof(sample));
    } while (length < 0 && errno == EINTR);
    failure = errno;
    close(fd);
    if (length < 0)
        return failure;
    if (memchr(sample, '\0', (size_t)length))
        return ENOEXEC;
    while (argv[argc])
        argc++;
    if (argc > SIZE_MAX / sizeof(*fallback) - 2)
        return ENOMEM;
    fallback = calloc(argc + 2, sizeof(*fallback));
    if (!fallback)
        return ENOMEM;
    fallback[0] = "/bin/sh";
    fallback[1] = (char *)path;
    for (size_t i = 1; i < argc; i++)
        fallback[i + 1] = argv[i];
    execve(fallback[0], fallback, envp);
    failure = errno;
    free(fallback);
    return failure;
}

static int try_path(const struct sh_state *state, char **argv, char **envp)
{
    const struct sh_var *variable = sh_var_find(state, "PATH");
    const char *start = variable && variable->has_value ? variable->value : "/usr/bin:/bin";
    int failure = ENOENT;

    if (!*argv[0])
        return ENOENT;
    if (strchr(argv[0], '/'))
        return execute_path(argv[0], argv, envp);
    for (;;) {
        const char *colon = strchr(start, ':');
        char *path = candidate(start, colon ? (size_t)(colon - start) : strlen(start), argv[0]);
        int error;

        if (!path)
            return ENOMEM;
        error = execute_path(path, argv, envp);
        free(path);
        if (error == EACCES)
            failure = error;
        else if (error != ENOENT && error != ENOTDIR)
            return error;
        if (!colon)
            return failure;
        start = colon + 1;
    }
}

static int execute_external(const struct sh_state *state, struct sh_state *redir_state,
                            char **argv, char **env, const struct sh_redir *redirs,
                            const char *known, bool standard)
{
    int error = ENOENT;

    if (sh_redir_apply(redir_state, redirs) != 0)
        return 1;
    if (known)
        error = execute_path(known, argv, env);
    if (!standard && (error == ENOENT || error == ENOTDIR || error == EACCES))
        error = try_path(state, argv, env);
    dprintf(STDERR_FILENO, "42sh: %s: %s\n", argv[0], strerror(error));
    return error == ENOENT || error == ENOTDIR ? 127 : 126;
}

static bool same_path(const struct sh_state *a, const struct sh_state *b)
{
    const struct sh_var *first = sh_var_find(a, "PATH");
    const struct sh_var *second = sh_var_find(b, "PATH");

    if (!first || !first->has_value || !second || !second->has_value)
        return (first && first->has_value) == (second && second->has_value);
    return strcmp(first->value, second->value) == 0;
}

/*
 * Redirections of external commands are expanded in the child, as in Bash: what
 * they assign is lost, and a failed one ends only the command.
 */
/* standard: search it where the standard utilities are, not in PATH. */
static int run_external(const struct sh_state *state, struct sh_state *redir_state,
                        char **argv, const struct sh_redir *redirs, bool standard)
{
    char **env = sh_env_build(state);
    /* Found before the fork, or it could not be remembered. The table is for the
       PATH of the shell, not for one that was set for this command. */
    char *utility = standard ? sh_standard_path_find(argv[0]) : NULL;
    const char *known = standard ? utility
        : same_path(state, redir_state) ? sh_hash_use(redir_state, argv[0]) : NULL;
    struct sh_jobs local;
    struct sh_jobs *jobs = state->jobs;
    struct sh_job *job;
    char *command;
    pid_t pid;
    int status = 1;

    if (!env) {
        free(utility);
        return 1;
    }
    if (state->exec_in_place) {
        status = execute_external(state, redir_state, argv, env, redirs, known, standard);
        sh_env_free(env);
        free(utility);
        return status;
    }
    if (!jobs) {
        sh_jobs_init(&local, -1);
        jobs = &local;
    }
    command = sh_command_text(state);
    job = sh_job_new(jobs, command ? command : argv[0], 1);
    free(command);
    if (job) {
        pid = sh_jobs_fork(jobs, job, true);
        if (pid == 0) {
            sh_trap_enter_child(redir_state);
            _exit(execute_external(state, redir_state, argv, env, redirs, known, standard));
        }
        if (pid < 0) {
            perror("42sh: fork");
            sh_job_discard(jobs, job);
        } else {
            sh_job_add(job, pid);
            status = sh_job_foreground(jobs, job, false);
        }
    }
    if (!state->jobs)
        sh_jobs_destroy(&local);
    sh_env_free(env);
    free(utility);
    return status;
}

static char *assignment_name(const char *word)
{
    const char *equals = strchr(word, '=');
    char *name;

    if (!equals)
        return NULL;
    name = strndup(word, (size_t)(equals - word));
    if (name && !sh_name_valid(name)) {
        free(name);
        return NULL;
    }
    return name;
}

static bool copy_state(struct sh_state *copy, const struct sh_state *state)
{
    const struct sh_var *var;

    *copy = (struct sh_state){
        .last_status = state->last_status,
        .last_pid = state->last_pid,
        .jobs = state->jobs,
        .command_line = state->command_line,
        .line = state->line,
        .command_begin = state->command_begin,
        .command_end = state->command_end,
        .interactive = state->interactive,
        .started_interactive = state->started_interactive,
        .reads_input = state->reads_input,
        .exec_in_place = state->exec_in_place,
        .pid = state->pid,
        .name = state->name,
        .params = {.items = state->params.items, .count = state->params.count},
        .loops = state->loops,
        .functions = state->functions,
        .depth = state->depth
    };
    for (var = state->vars; var; var = var->next) {
        bool ok = var->has_value ? sh_var_set(copy, var->name, var->value, var->exported)
                                 : sh_var_export(copy, var->name);

        if (!ok) {
            sh_state_destroy(copy);
            return false;
        }
        if (var->readonly)
            sh_var_lock(copy, var->name);
    }
    copy->options = state->options;
    copy->option_offset = state->option_offset;
    return true;
}

static bool assigns(const struct sh_node *node, size_t count, const char *name)
{
    size_t length = strlen(name);

    for (size_t i = 0; i < count; i++) {
        if (strncmp(node->words[i], name, length) == 0 && node->words[i][length] == '=')
            return true;
    }
    return false;
}

/*
 * Prefix assignments last only for the command, but what ${name:=word} assigned
 * while expanding them belongs to the shell. The first count assignments have
 * already been made in child, so their names are no evidence of a default.
 */
static bool keep_defaults(struct sh_state *shell, const struct sh_state *child,
                          const struct sh_node *node, size_t count)
{
    for (const struct sh_var *var = child->vars; var; var = var->next) {
        const struct sh_var *old = sh_var_find(shell, var->name);

        if (!var->has_value || assigns(node, count, var->name)
            || (old && old->has_value && strcmp(old->value, var->value) == 0))
            continue;
        if (!sh_var_set(shell, var->name, var->value, false))
            return false;
    }
    return true;
}

/*
 * If state is a copy made for one command, shell is the original. substatus, if
 * not null, receives the status of the last command substitution. words, if not null,
 * are the command, to be traced behind the assignments.
 */
static bool apply_assignments(struct sh_state *state, struct sh_state *shell,
                              const struct sh_node *node, size_t count, bool exported,
                              char *const words[], int *substatus)
{
    for (size_t i = 0; i < count; i++) {
        const char *raw = strchr(node->words[i], '=') + 1;
        char *name = assignment_name(node->words[i]);
        char *value = sh_expand_assignment(state, raw, substatus);
        bool ok = name && value;

        /* Only a word with another equals sign can hold ${name:=word}. */
        if (ok && shell && strchr(raw, '='))
            ok = keep_defaults(shell, state, node, i);
        if (ok)
            sh_trace_assignment(state, name, value);
        ok = ok && sh_var_writable(state, name) && sh_var_set(state, name, value, exported);
        free(name);
        free(value);
        if (!ok)
            return false;
    }
    if (words)
        sh_trace(state, words);
    return true;
}

/* The status after sh_redir_begin failed for a command run by the shell. */
static int redirection_failed(struct sh_state *state, int result)
{
    return result == SH_REDIR_EXPANSION ? sh_compound_abandon(state) : 1;
}

static bool expand_words(struct sh_state *state, const struct sh_node *node,
                         size_t first, struct sh_fields *fields, int *substatus)
{
    size_t command = first;
    bool declaration;

    while (command + 1 < node->word_count && strcmp(node->words[command], "command") == 0)
        command++;
    declaration = command < node->word_count && (strcmp(node->words[command], "export") == 0
        || strcmp(node->words[command], "readonly") == 0);

    for (size_t i = first; i < node->word_count; i++) {
        char *name = declaration ? assignment_name(node->words[i]) : NULL;
        bool ok = name ? sh_expand_declaration(state, node->words[i], fields)
                       : sh_expand_fields(state, node->words[i], fields, substatus);

        free(name);
        if (!ok)
            return false;
    }
    return true;
}

static bool special_builtin(const char *name)
{
    static const char *const names[] = {
        ":", ".", "break", "continue", "eval", "exec", "exit", "export", "readonly", "return",
        "set", "shift", "times", "trap", "unset",
    };

    for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
        if (strcmp(name, names[i]) == 0)
            return true;
    }
    return false;
}

/*
 * Run a program in place of the shell, or without one keep the redirections. The
 * shell goes on after an error only if it is interactive.
 */
static int exec_builtin(struct sh_state *state, char **argv, struct sh_redir_saved *saved)
{
    char **command = argv + (argv[1] && strcmp(argv[1], "--") == 0 ? 2 : 1);
    char **env;
    int status = 1;

    if (!*command) {
        sh_redir_keep(saved);
        return 0;
    }
    env = sh_env_build(state);
    if (env) {
        if (state->interactive)
            sh_history_persist();
        if (state->jobs)
            sh_jobs_release(state->jobs);
        sh_trap_keep_ignored();
        status = execute_external(state, state, command, env, NULL, NULL, false);
        if (state->jobs)
            sh_jobs_retake(state->jobs);
        sh_env_free(env);
    }
    sh_redir_end(saved);
    state->exit_requested = !state->interactive;
    return status;
}

/* special: an error can end the shell. */
static int builtin(struct sh_state *state, struct sh_state *redir_state,
                   char **argv, const struct sh_redir *redirs, bool special)
{
    struct sh_redir_saved *saved = NULL;
    int status = fflush(NULL) == EOF ? 1 : sh_redir_begin(redir_state, redirs, &saved);

    if (status != 0) {
        if (!state->interactive && special)
            state->exit_requested = true;
        return redirection_failed(redir_state, status);
    }
    if (strcmp(argv[0], "exec") == 0)
        return exec_builtin(state, argv, saved);
    status = sh_run_builtin(state, argv);
    if ((status & SH_SPECIAL_ERROR) && special && !state->interactive)
        state->exit_requested = true;
    status &= SH_SPECIAL_ERROR - 1;
    if (fflush(stdout) == EOF && status == 0)
        status = 1;
    if (sh_redir_end(saved) != 0 && status == 0)
        status = 1;
    clearerr(stdout);
    clearerr(stderr);
    return status;
}

static bool restore_variable(struct sh_state *state, const struct sh_state *before,
                             const char *name)
{
    const struct sh_var *old = sh_var_find(before, name);
    unsigned options = state->options;
    bool ok = true;

    sh_var_unset(state, name);
    /* It is exported only if it was before. */
    state->options &= ~(unsigned)SH_ALLEXPORT;
    if (old)
        ok = old->has_value ? sh_var_set(state, name, old->value, old->exported)
                            : sh_var_export(state, name);
    state->options = options;
    return ok;
}

static int call_function(struct sh_state *state, struct sh_function *function,
                         char **argv)
{
    struct sh_state outer = *state;
    int status;

    if (!sh_compound_enter(state))
        return 1;
    state->params = (struct sh_params){.items = argv + 1};
    while (state->params.items[state->params.count])
        state->params.count++;
    state->command_line = function->source;
    state->line = function->line;
    state->exec_in_place = false;
    state->loops = 0;
    state->functions++;
    status = sh_execute(state, function->body);
    if (state->jump == SH_JUMP_RETURN)
        state->jump = SH_JUMP_NONE;
    sh_params_free(&state->params);
    state->params = outer.params;
    state->command_line = outer.command_line;
    state->line = outer.line;
    state->command_begin = outer.command_begin;
    state->command_end = outer.command_end;
    state->exec_in_place = outer.exec_in_place;
    state->loops = outer.loops;
    state->functions = outer.functions;
    sh_compound_leave(state);
    return status;
}

static int run_function(struct sh_state *state, char **argv, const struct sh_redir *redirs)
{
    struct sh_function *function = sh_function_acquire(argv[0]);
    struct sh_redir_saved *saved = NULL;
    int status = fflush(NULL) == EOF ? 1 : sh_redir_begin(state, redirs, &saved);

    if (status != 0) {
        sh_function_release(function);
        return redirection_failed(state, status);
    }
    if (state->exec_in_place) {
        state->interactive = false;
        sh_redir_keep(saved);
        saved = NULL;
    }
    status = call_function(state, function, argv);
    sh_function_release(function);
    if (fflush(NULL) == EOF && status == 0)
        status = 1;
    return sh_redir_end(saved) != 0 && status == 0 ? 1 : status;
}

/* What is left of a command once the words "command" before it are taken off. */
struct call {
    char **argv;
    char **words;  /* All of them. */
    bool plain;    /* No function, and a special builtin is like any other. */
    bool standard; /* Search it where the standard utilities are. */
};

static struct call find_call(char **argv)
{
    struct call call = {.argv = argv, .words = argv};

    while (strcmp(call.argv[0], "command") == 0
        && (call.plain || !sh_function_find("command"))) {
        size_t skipped = sh_command_prefix(call.argv, &call.standard);

        if (skipped == 0)
            break;
        call.argv += skipped;
        call.plain = true;
    }
    return call;
}

/* Does the builtin run commands in this shell or set variables of it? */
static bool needs_shell(const char *name)
{
    return special_builtin(name) || strcmp(name, "fc") == 0 || strcmp(name, "read") == 0
        || strcmp(name, "getopts") == 0;
}

/*
 * A command that needs this shell cannot get a copy of the state with the
 * assignments. They are made here and taken back afterwards.
 */
static int run_here_with_assignments(struct sh_state *state, const struct sh_node *node,
                                     const struct call *call, size_t first)
{
    struct sh_state before;
    int status;

    if (!copy_state(&before, state))
        return 1;
    if (!apply_assignments(state, NULL, node, first, true, call->words, NULL))
        status = sh_compound_abandon(state);
    else if (!call->plain && sh_function_find(call->argv[0]))
        status = run_function(state, call->argv, node->redirs);
    else
        status = builtin(state, state, call->argv, node->redirs, false);
    for (size_t i = 0; i < first; i++) {
        char *name = assignment_name(node->words[i]);

        if (!name || !restore_variable(state, &before, name))
            status = 1;
        free(name);
    }
    sh_state_destroy(&before);
    return status;
}

static int run_with_copy(struct sh_state *state, const struct sh_node *node,
                         const struct call *call, size_t first)
{
    struct sh_state child;
    int status;

    if (!copy_state(&child, state))
        return 1;
    if (!apply_assignments(&child, state, node, first, true, call->words, NULL)) {
        status = sh_compound_abandon(state);
    } else if (sh_is_builtin(call->argv[0])) {
        status = builtin(&child, state, call->argv, node->redirs, false);
        if (strcmp(call->argv[0], "cd") == 0 && status == 0) {
            const struct sh_var *cwd = sh_var_find(&child, "PWD");
            const struct sh_var *previous = sh_var_find(&child, "OLDPWD");

            if ((cwd && !sh_var_set(state, "PWD", cwd->value, true))
                || (previous && !sh_var_set(state, "OLDPWD", previous->value, true)))
                status = 1;
        }
    } else {
        status = run_external(&child, state, call->argv, node->redirs, call->standard);
    }
    sh_state_destroy(&child);
    return status;
}

static int run_with_assignments(struct sh_state *state, const struct sh_node *node,
                                char **argv, size_t first)
{
    struct call call = find_call(argv);
    const char *name = call.argv[0];
    /* Only the special builtins come before functions. */
    bool special = !call.plain && special_builtin(name);
    bool function = !call.plain && !special && sh_function_find(name);

    if (special) {
        if (!apply_assignments(state, NULL, node, first, true, call.words, NULL))
            return sh_compound_abandon(state);
        return builtin(state, state, call.argv, node->redirs, true);
    }
    if (first > 0)
        return function || needs_shell(name) ? run_here_with_assignments(state, node, &call, first)
                                             : run_with_copy(state, node, &call, first);
    sh_trace(state, call.words);
    if (function)
        return run_function(state, call.argv, node->redirs);
    if (sh_is_builtin(name))
        return builtin(state, state, call.argv, node->redirs, false);
    return run_external(state, state, call.argv, node->redirs, call.standard);
}

static int run_without_command(struct sh_state *state, const struct sh_node *node,
                               size_t count, int status)
{
    struct sh_redir_saved *saved = NULL;
    int result = sh_redir_begin(state, node->redirs, &saved);

    if (result != 0)
        return redirection_failed(state, result);
    if (!apply_assignments(state, NULL, node, count, false, NULL, &status))
        status = sh_compound_abandon(state);
    return sh_redir_end(saved) != 0 ? 1 : status;
}

static int command(struct sh_state *state, const struct sh_node *node)
{
    size_t first = 0;
    struct sh_fields fields = {0};
    struct sh_procsub_scope scope;
    int substatus = 0;
    int status;
    bool expanded;

    /* The scope of the process substitutions of this command. */
    sh_procsub_scope_begin(&scope, node->redirs);
    while (first < node->word_count) {
        char *name = assignment_name(node->words[first]);
        if (!name)
            break;
        free(name);
        first++;
    }
    expanded = expand_words(state, node, first, &fields, &substatus);
    /* Whatever is not another exit makes the next one warn again. */
    if (!expanded || fields.count == 0 || strcmp(fields.items[0], "exit") != 0)
        state->exit_warning = false;
    if (!expanded)
        status = sh_compound_abandon(state);
    else if (fields.count == 0)
        status = run_without_command(state, node, first, substatus);
    else
        status = run_with_assignments(state, node, fields.items, first);
    sh_fields_destroy(&fields);
    sh_procsub_scope_end(&scope);
    return status;
}

static bool control_node(const struct sh_node *node)
{
    return node->kind == SH_SEQUENCE || node->kind == SH_IF_AND || node->kind == SH_IF_OR;
}

static bool take_right(const struct sh_node *node, int status)
{
    return node->kind == SH_SEQUENCE || (node->kind == SH_IF_AND && status == 0)
        || (node->kind == SH_IF_OR && status != 0);
}

static int execute_compound(struct sh_state *state, const struct sh_node *node)
{
    struct sh_redir_saved *saved = NULL;
    struct sh_procsub_scope scope;
    bool runs_in_own_process = state->runs_in_own_process;
    int status;

    state->runs_in_own_process = false;
    /* The scope of the process substitutions of this command. */
    sh_procsub_scope_begin(&scope, node->redirs);
    status = fflush(NULL) == EOF ? 1 : sh_redir_begin(state, node->redirs, &saved);
    if (status != 0) {
        status = redirection_failed(state, status);
        sh_compound_failed(state);
    } else {
        if (runs_in_own_process) {
            sh_redir_keep(saved);
            saved = NULL;
        }
        status = sh_compound_run(state, node);
        if (fflush(NULL) == EOF)
            status = 1;
        if (sh_redir_end(saved) != 0)
            status = 1;
    }
    sh_procsub_scope_end(&scope);
    return status;
}

static int execute_subshell(struct sh_state *state, const struct sh_node *node)
{
    struct sh_jobs local;
    struct sh_jobs *jobs = state->jobs;
    struct sh_job *job;
    char *command;
    int status = 1;
    pid_t pid;

    if (state->runs_in_own_process)
        return execute_compound(state, node);
    if (fflush(NULL) == EOF)
        return 1;
    if (!jobs) {
        sh_jobs_init(&local, -1);
        jobs = &local;
    }
    command = sh_command_text(state);
    job = sh_job_new(jobs, command ? command : "subshell", 1);
    free(command);
    if (job) {
        pid = sh_jobs_fork(jobs, job, true);
        if (pid == 0) {
            struct sh_jobs local;

            sh_trap_enter_child(state);
            sh_redir_enter_child();
            sh_jobs_destroy(jobs);
            sh_jobs_init(&local, -1);
            state->jobs = &local;
            state->interactive = false;
            state->runs_in_own_process = true;
            _exit(sh_trap_finish(state, execute_compound(state, node)));
        }
        if (pid < 0) {
            perror("42sh: fork");
            sh_job_discard(jobs, job);
        } else {
            sh_job_add(job, pid);
            status = sh_job_foreground(jobs, job, false);
        }
    }
    if (!state->jobs)
        sh_jobs_destroy(&local);
    return status;
}

static int execute_leaf(struct sh_state *state, const struct sh_node *node)
{
    if (node->kind == SH_COMMAND) {
        state->command_begin = node->begin;
        state->command_end = node->end;
        return command(state, node);
    }
    if (node->kind == SH_GROUP)
        return execute_compound(state, node);
    state->exit_warning = false;
    if (node->kind == SH_NOT) {
        state->tested++;
        sh_execute(state, node->left);
        state->tested--;
        return state->jump == SH_JUMP_NONE && !state->exit_requested
            ? state->last_status == 0 : state->last_status;
    }
    if (node->kind == SH_IF || node->kind == SH_WHILE || node->kind == SH_UNTIL
        || node->kind == SH_FOR || node->kind == SH_CASE)
        return execute_compound(state, node);
    if (node->kind == SH_FUNCTION)
        return sh_compound_define(state, node);
    if (node->kind == SH_SUBSHELL) {
        state->command_begin = node->begin;
        state->command_end = node->end;
        return execute_subshell(state, node);
    }
    if (node->kind == SH_PIPELINE) {
        state->command_begin = node->begin;
        state->command_end = node->end;
        return sh_run_pipeline(state, node, true);
    }
    if (node->kind == SH_ASYNC) {
        state->command_begin = node->begin;
        state->command_end = node->end;
        return sh_run_pipeline(state, node->left, false);
    }
    fputs("42sh: unsupported AST node\n", stderr);
    return 2;
}

/* Is it a command that a failure of ends the shell with errexit? */
static bool is_checked(const struct sh_node *node)
{
    return node->kind == SH_COMMAND || node->kind == SH_PIPELINE || node->kind == SH_SUBSHELL;
}

int sh_execute(struct sh_state *state, const struct sh_node *node)
{
    size_t conditions = 0; /* The lists in parents whose left side runs. */
    const struct sh_node **parents = NULL;
    size_t used = 0;
    size_t capacity = 0;

    while (node && !state->exit_requested && state->jump == SH_JUMP_NONE
        && (state->started_interactive || !sh_option_on(state, SH_NOEXEC))) {
        if (control_node(node)) {
            if (used == capacity) {
                size_t next = capacity ? capacity * 2 : 16;
                const struct sh_node **grown = NULL;

                if (next > capacity && next <= SIZE_MAX / sizeof(*parents))
                    grown = realloc(parents, next * sizeof(*parents));
                if (!grown) {
                    fputs("42sh: out of memory\n", stderr);
                    state->last_status = 1;
                    break;
                }
                parents = grown;
                capacity = next;
            }
            parents[used++] = node;
            conditions += node->kind != SH_SEQUENCE;
            node = node->left;
            continue;
        }
        state->tested += conditions > 0;
        state->last_status = execute_leaf(state, node);
        state->tested -= conditions > 0;
        if (state->last_status != 0 && conditions == 0 && is_checked(node))
            sh_compound_failed(state);
        sh_compound_check(state);
        node = NULL;
        while (used && !node) {
            const struct sh_node *parent = parents[--used];

            conditions -= parent->kind != SH_SEQUENCE;
            if (take_right(parent, state->last_status))
                node = parent->right;
        }
    }
    free(parents);
    return state->last_status;
}
