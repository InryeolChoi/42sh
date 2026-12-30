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

static char *join_directory_and_command(const char *directory, size_t len, const char *command)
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

static int execute_program(const char *path, char **argv, char **envp)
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

static int search_path_and_execute(const struct sh_state *state, char **argv, char **envp)
{
    const char *directory = sh_var_value(state, "PATH", "/usr/bin:/bin");
    int failure = ENOENT;

    if (!*argv[0])
        return ENOENT;
    if (strchr(argv[0], '/'))
        return execute_program(argv[0], argv, envp);
    for (;;) {
        size_t length = strcspn(directory, ":");
        char *path = join_directory_and_command(directory, length, argv[0]);
        int error;

        if (!path)
            return ENOMEM;
        error = execute_program(path, argv, envp);
        free(path);
        if (error == EACCES)
            failure = error;
        else if (error != ENOENT && error != ENOTDIR)
            return error;
        if (directory[length] == '\0')
            return failure;
        directory += length + 1;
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
        error = execute_program(known, argv, env);
    if (!standard && (error == ENOENT || error == ENOTDIR || error == EACCES))
        error = search_path_and_execute(state, argv, env);
    dprintf(STDERR_FILENO, "42sh: %s: %s\n", argv[0], strerror(error));
    if (error == ENOENT || error == ENOTDIR)
        return 127;
    return 126;
}

static bool have_same_path(const struct sh_state *a, const struct sh_state *b)
{
    const struct sh_var *first = sh_var_find(a, "PATH");
    const struct sh_var *second = sh_var_find(b, "PATH");

    if (!first || !first->has_value || !second || !second->has_value)
        return (first && first->has_value) == (second && second->has_value);
    return strcmp(first->value, second->value) == 0;
}

static int run_external_command(const struct sh_state *state, struct sh_state *redir_state,
                                char **argv, const struct sh_redir *redirs, bool standard)
{
    char **env = sh_env_build(state);
    char *utility = NULL;
    const char *known = NULL;
    struct sh_jobs local;
    struct sh_jobs *jobs = state->jobs;
    struct sh_job *job;
    char *command;
    pid_t pid;
    int status = 1;

    if (!env)
        return 1;
    if (standard) {
        utility = sh_standard_path_find(argv[0]);
        known = utility;
    } else if (have_same_path(state, redir_state)) {
        known = sh_hash_find_path(redir_state, argv[0]);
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
        sigset_t before;

        pid = sh_jobs_fork(jobs, job, true, &before);
        if (pid == 0) {
            sh_trap_reset_in_child(redir_state);
            sigprocmask(SIG_SETMASK, &before, NULL);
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
    if (name && !sh_is_valid_name(name)) {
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
        .loop_depth = state->loop_depth,
        .function_depth = state->function_depth,
        .nesting_depth = state->nesting_depth
    };
    for (var = state->vars; var; var = var->next) {
        bool ok;

        if (var->has_value)
            ok = sh_var_set(copy, var->name, var->value, var->exported);
        else
            ok = sh_var_export(copy, var->name);
        if (!ok) {
            sh_state_destroy(copy);
            return false;
        }
        if (var->readonly)
            sh_var_set_readonly(copy, var->name);
    }
    copy->options = state->options;
    copy->getopts_offset = state->getopts_offset;
    return true;
}

static bool has_assignment_to(const struct sh_node *node, size_t count, const char *name)
{
    size_t length = strlen(name);

    for (size_t i = 0; i < count; i++) {
        if (strncmp(node->words[i], name, length) == 0 && node->words[i][length] == '=')
            return true;
    }
    return false;
}

static bool copy_default_assignments(struct sh_state *shell, const struct sh_state *child,
                                     const struct sh_node *node, size_t count)
{
    for (const struct sh_var *var = child->vars; var; var = var->next) {
        const struct sh_var *old = sh_var_find(shell, var->name);

        if (!var->has_value || has_assignment_to(node, count, var->name)
            || (old && old->has_value && strcmp(old->value, var->value) == 0))
            continue;
        if (!sh_var_set(shell, var->name, var->value, false))
            return false;
    }
    return true;
}

static bool apply_assignments(struct sh_state *state, struct sh_state *shell,
                              const struct sh_node *node, size_t count, bool exported,
                              char *const words[], int *substatus)
{
    for (size_t i = 0; i < count; i++) {
        const char *raw = strchr(node->words[i], '=') + 1;
        char *name = assignment_name(node->words[i]);
        char *value = sh_expand_assignment(state, raw, substatus);
        bool ok = name && value;

        if (ok && shell && strchr(raw, '='))
            ok = copy_default_assignments(shell, state, node, i);
        if (ok)
            sh_trace_assignment(state, name, value);
        ok = ok && sh_var_is_writable(state, name) && sh_var_set(state, name, value, exported);
        free(name);
        free(value);
        if (!ok)
            return false;
    }
    if (words)
        sh_trace(state, words);
    return true;
}

static int flush_and_redirect(struct sh_state *state, const struct sh_redir *redirs,
                              struct sh_redir_saved **saved)
{
    if (fflush(NULL) == EOF)
        return 1;
    return sh_redir_apply_temporarily(state, redirs, saved);
}

static int status_after_failed_redirection(struct sh_state *state, int result)
{
    if (result == SH_REDIR_EXPANSION)
        return sh_stop_after_error(state);
    return 1;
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
        char *name = NULL;
        bool ok;

        if (declaration)
            name = assignment_name(node->words[i]);
        if (name)
            ok = sh_expand_declaration(state, node->words[i], fields);
        else
            ok = sh_expand_fields(state, node->words[i], fields, substatus);
        free(name);
        if (!ok)
            return false;
    }
    return true;
}

static bool is_special_builtin(const char *name)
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

static int exec_builtin(struct sh_state *state, char **argv, struct sh_redir_saved *saved)
{
    char **command = argv + sh_first_operand(argv);
    char **env;
    int status = 1;

    if (!*command) {
        sh_redir_make_permanent(saved);
        return 0;
    }
    env = sh_env_build(state);
    if (env) {
        if (state->interactive)
            sh_history_save();
        if (state->jobs)
            sh_jobs_give_back_terminal(state->jobs);
        sh_trap_ignore_again();
        status = execute_external(state, state, command, env, NULL, NULL, false);
        if (state->jobs)
            sh_jobs_take_back_terminal(state->jobs);
        sh_env_free(env);
    }
    sh_redir_undo(saved);
    state->exit_requested = !state->interactive;
    return status;
}

static bool special_builtin_failure_ends_shell(const struct sh_state *state)
{
    return !state->started_interactive || !state->interactive;
}

static bool unread_commands_end_shell(const struct sh_state *state)
{
    return !state->started_interactive || state->background_job;
}

static int run_builtin(struct sh_state *state, struct sh_state *redir_state,
                       char **argv, const struct sh_redir *redirs, bool special)
{
    struct sh_redir_saved *saved = NULL;
    int status = flush_and_redirect(redir_state, redirs, &saved);

    if (status != 0) {
        if (special && special_builtin_failure_ends_shell(state))
            state->exit_requested = true;
        return status_after_failed_redirection(redir_state, status);
    }
    if (strcmp(argv[0], "exec") == 0)
        return exec_builtin(state, argv, saved);
    status = sh_run_builtin(state, argv);
    if ((status & SH_SPECIAL_ERROR) && special) {
        bool unread = (status & SH_UNREAD_COMMANDS) != 0;

        if (unread ? unread_commands_end_shell(state)
                    : special_builtin_failure_ends_shell(state))
            state->exit_requested = true;
    }
    status &= SH_SPECIAL_ERROR - 1;
    if (fflush(stdout) == EOF && status == 0)
        status = 1;
    if (sh_redir_undo(saved) != 0 && status == 0)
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
    state->options &= ~(unsigned)SH_ALLEXPORT;
    if (old && old->has_value)
        ok = sh_var_set(state, name, old->value, old->exported);
    else if (old)
        ok = sh_var_export(state, name);
    state->options = options;
    return ok;
}

static int call_function(struct sh_state *state, struct sh_function *function,
                         char **argv)
{
    struct sh_state outer = *state;
    int status;

    if (!sh_nesting_enter(state))
        return 1;
    state->params = (struct sh_params){.items = argv + 1};
    while (state->params.items[state->params.count])
        state->params.count++;
    state->command_line = function->source;
    state->line = function->line;
    state->exec_in_place = false;
    state->loop_depth = 0;
    state->function_depth++;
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
    state->loop_depth = outer.loop_depth;
    state->function_depth = outer.function_depth;
    sh_nesting_leave(state);
    return status;
}

static int run_function(struct sh_state *state, char **argv, const struct sh_redir *redirs)
{
    struct sh_function *function = sh_function_acquire(argv[0]);
    struct sh_redir_saved *saved = NULL;
    int status = flush_and_redirect(state, redirs, &saved);

    if (status != 0) {
        sh_function_release(function);
        return status_after_failed_redirection(state, status);
    }
    if (state->exec_in_place) {
        state->interactive = false;
        sh_redir_make_permanent(saved);
        saved = NULL;
    }
    status = call_function(state, function, argv);
    sh_function_release(function);
    if (fflush(NULL) == EOF && status == 0)
        status = 1;
    if (sh_redir_undo(saved) != 0 && status == 0)
        status = 1;
    return status;
}

struct call {
    char **argv;
    char **words;
    bool plain;
    bool standard;
};

static struct call find_what_to_call(char **argv)
{
    struct call call = {.argv = argv, .words = argv};

    while (strcmp(call.argv[0], "command") == 0
        && (call.plain || !sh_function_find("command"))) {
        size_t skipped = sh_command_name_index(call.argv, &call.standard);

        if (skipped == 0)
            break;
        call.argv += skipped;
        call.plain = true;
    }
    return call;
}

static bool needs_this_shell(const char *name)
{
    return is_special_builtin(name) || strcmp(name, "fc") == 0 || strcmp(name, "read") == 0
        || strcmp(name, "getopts") == 0;
}

static int run_here_with_assignments(struct sh_state *state, const struct sh_node *node,
                                     const struct call *call, size_t first)
{
    struct sh_state before;
    int status;

    if (!copy_state(&before, state))
        return 1;
    if (!apply_assignments(state, NULL, node, first, true, call->words, NULL))
        status = sh_stop_after_error(state);
    else if (!call->plain && sh_function_find(call->argv[0]))
        status = run_function(state, call->argv, node->redirs);
    else
        status = run_builtin(state, state, call->argv, node->redirs, false);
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
        status = sh_stop_after_error(state);
    } else if (sh_is_builtin(call->argv[0])) {
        status = run_builtin(&child, state, call->argv, node->redirs, false);
        if (strcmp(call->argv[0], "cd") == 0 && status == 0) {
            const struct sh_var *cwd = sh_var_find(&child, "PWD");
            const struct sh_var *previous = sh_var_find(&child, "OLDPWD");

            if ((cwd && !sh_var_set(state, "PWD", cwd->value, true))
                || (previous && !sh_var_set(state, "OLDPWD", previous->value, true)))
                status = 1;
        }
    } else {
        status = run_external_command(&child, state, call->argv, node->redirs, call->standard);
    }
    sh_state_destroy(&child);
    return status;
}

static int run_with_assignments(struct sh_state *state, const struct sh_node *node,
                                char **argv, size_t first)
{
    struct call call = find_what_to_call(argv);
    const char *name = call.argv[0];
    bool special = !call.plain && is_special_builtin(name);
    bool function = !call.plain && !special && sh_function_find(name);

    if (special) {
        if (!apply_assignments(state, NULL, node, first, true, call.words, NULL))
            return sh_stop_after_error(state);
        return run_builtin(state, state, call.argv, node->redirs, true);
    }
    if (first > 0 && (function || needs_this_shell(name)))
        return run_here_with_assignments(state, node, &call, first);
    if (first > 0)
        return run_with_copy(state, node, &call, first);
    sh_trace(state, call.words);
    if (function)
        return run_function(state, call.argv, node->redirs);
    if (sh_is_builtin(name))
        return run_builtin(state, state, call.argv, node->redirs, false);
    return run_external_command(state, state, call.argv, node->redirs, call.standard);
}

static int stop_after_assignment_error(struct sh_state *state)
{
    int status = sh_stop_after_error(state);

    if (state->errexit_suspended == 0 && sh_option_on(state, SH_ERREXIT))
        state->exit_requested = true;
    return status;
}

static int run_without_command(struct sh_state *state, const struct sh_node *node,
                               size_t count, int status)
{
    struct sh_redir_saved *saved = NULL;
    int result = sh_redir_apply_temporarily(state, node->redirs, &saved);

    if (result != 0)
        return status_after_failed_redirection(state, result);
    if (!apply_assignments(state, NULL, node, count, false, NULL, &status))
        status = stop_after_assignment_error(state);
    if (sh_redir_undo(saved) != 0)
        return 1;
    return status;
}

static int execute_simple_command(struct sh_state *state, const struct sh_node *node)
{
    size_t first = 0;
    struct sh_fields fields = {0};
    struct sh_procsub_scope scope;
    int substatus = 0;
    int status;
    bool expanded;

    sh_procsub_scope_begin(&scope, node->redirs);
    while (first < node->word_count) {
        char *name = assignment_name(node->words[first]);
        if (!name)
            break;
        free(name);
        first++;
    }
    expanded = expand_words(state, node, first, &fields, &substatus);
    if (!expanded || fields.count == 0 || strcmp(fields.items[0], "exit") != 0)
        state->exit_warning = false;
    if (!expanded)
        status = sh_stop_after_error(state);
    else if (fields.count == 0)
        status = run_without_command(state, node, first, substatus);
    else
        status = run_with_assignments(state, node, fields.items, first);
    sh_fields_destroy(&fields);
    sh_procsub_scope_end(&scope);
    return status;
}

static bool is_control_node(const struct sh_node *node)
{
    return node->kind == SH_SEQUENCE || node->kind == SH_IF_AND || node->kind == SH_IF_OR;
}

static bool should_run_right_side(const struct sh_node *node, int status)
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
    sh_procsub_scope_begin(&scope, node->redirs);
    status = flush_and_redirect(state, node->redirs, &saved);
    if (status != 0) {
        status = status_after_failed_redirection(state, status);
        sh_apply_errexit(state);
    } else {
        if (runs_in_own_process) {
            sh_redir_make_permanent(saved);
            saved = NULL;
        }
        status = sh_run_compound(state, node);
        if (fflush(NULL) == EOF)
            status = 1;
        if (sh_redir_undo(saved) != 0)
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
        sigset_t before;

        pid = sh_jobs_fork(jobs, job, true, &before);
        if (pid == 0) {
            struct sh_jobs local;

            sh_trap_reset_in_child(state);
            sigprocmask(SIG_SETMASK, &before, NULL);
            sh_redir_close_saved_in_child();
            sh_jobs_destroy(jobs);
            sh_jobs_init(&local, -1);
            state->jobs = &local;
            state->interactive = false;
            state->runs_in_own_process = true;
            _exit(sh_trap_run_exit(state, execute_compound(state, node)));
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

static int execute_single_node(struct sh_state *state, const struct sh_node *node)
{
    if (node->kind == SH_COMMAND) {
        state->command_begin = node->begin;
        state->command_end = node->end;
        return execute_simple_command(state, node);
    }
    if (node->kind == SH_GROUP)
        return execute_compound(state, node);
    state->exit_warning = false;
    if (node->kind == SH_NOT) {
        state->errexit_suspended++;
        sh_execute(state, node->left);
        state->errexit_suspended--;
        if (state->jump == SH_JUMP_STOPPED)
            return state->last_status == 0;
        if (state->jump != SH_JUMP_NONE || state->exit_requested)
            return state->last_status;
        return state->last_status == 0;
    }
    if (node->kind == SH_IF || node->kind == SH_WHILE || node->kind == SH_UNTIL
        || node->kind == SH_FOR || node->kind == SH_CASE)
        return execute_compound(state, node);
    if (node->kind == SH_FUNCTION)
        return sh_define_function(state, node);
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

static bool is_checked_by_errexit(const struct sh_node *node)
{
    return node->kind == SH_COMMAND || node->kind == SH_PIPELINE || node->kind == SH_SUBSHELL;
}

int sh_execute(struct sh_state *state, const struct sh_node *node)
{
    size_t conditions = 0;
    const struct sh_node **parents = NULL;
    size_t used = 0;
    size_t capacity = 0;

    while (node && !state->exit_requested && state->jump == SH_JUMP_NONE
        && (state->started_interactive || !sh_option_on(state, SH_NOEXEC))) {
        if (is_control_node(node)) {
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
        state->errexit_suspended += conditions > 0;
        state->last_status = execute_single_node(state, node);
        state->errexit_suspended -= conditions > 0;
        if (state->last_status != 0 && conditions == 0 && is_checked_by_errexit(node))
            sh_apply_errexit(state);
        sh_handle_interruption(state);
        node = NULL;
        while (used && !node) {
            const struct sh_node *parent = parents[--used];

            conditions -= parent->kind != SH_SEQUENCE;
            if (should_run_right_side(parent, state->last_status))
                node = parent->right;
        }
    }
    free(parents);
    return state->last_status;
}
