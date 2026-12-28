#include "shell.h"
#include "builtins.h"

#include <errno.h>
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

static int try_path(const struct sh_state *state, char **argv, char **envp)
{
    const struct sh_var *variable = sh_var_find(state, "PATH");
    const char *start = variable ? variable->value : "/usr/bin:/bin";
    int failure = ENOENT;

    if (!*argv[0])
        return ENOENT;
    if (strchr(argv[0], '/')) {
        execve(argv[0], argv, envp);
        return errno;
    }
    for (;;) {
        const char *colon = strchr(start, ':');
        char *path = candidate(start, colon ? (size_t)(colon - start) : strlen(start), argv[0]);
        int error;

        if (!path)
            return ENOMEM;
        execve(path, argv, envp);
        error = errno;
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

static int run_external(const struct sh_state *state, char **argv)
{
    char **env = sh_env_build(state);
    pid_t pid;
    int status;

    if (!env)
        return 1;
    pid = fork();
    if (pid == 0) {
        int error = try_path(state, argv, env);
        dprintf(STDERR_FILENO, "42sh: %s: %s\n", argv[0], strerror(error));
        _exit(error == ENOENT || error == ENOTDIR ? 127 : 126);
    }
    sh_env_free(env);
    if (pid < 0) {
        perror("42sh: fork");
        return 1;
    }
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            perror("42sh: waitpid");
            return 1;
        }
    }
    if (WIFSIGNALED(status))
        return 128 + WTERMSIG(status);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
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

    *copy = (struct sh_state){.last_status = state->last_status};
    for (var = state->vars; var; var = var->next) {
        if (!sh_var_set(copy, var->name, var->value, var->exported)) {
            sh_state_destroy(copy);
            return false;
        }
    }
    return true;
}

static bool apply_assignments(struct sh_state *state, const struct sh_node *node,
                              size_t count, bool exported)
{
    for (size_t i = 0; i < count; i++) {
        char *name = assignment_name(node->words[i]);
        char *value = sh_expand_word(state, strchr(node->words[i], '=') + 1);
        bool ok = name && value && sh_var_set(state, name, value, exported);
        free(name);
        free(value);
        if (!ok)
            return false;
    }
    return true;
}

static int builtin(struct sh_state *state, char **argv)
{
    int status = sh_run_builtin(state, argv);

    if (fflush(stdout) == EOF && status == 0)
        status = 1;
    return status;
}

static bool special_builtin(const char *name)
{
    return strcmp(name, "exit") == 0 || strcmp(name, "export") == 0
        || strcmp(name, "set") == 0 || strcmp(name, "unset") == 0;
}

static int run_with_assignments(struct sh_state *state, const struct sh_node *node,
                                char **argv, size_t first)
{
    struct sh_state child;
    int status = 1;

    if (first == 0)
        return sh_is_builtin(argv[0]) ? builtin(state, argv) : run_external(state, argv);
    if (special_builtin(argv[0])) {
        if (!apply_assignments(state, node, first, true))
            return 1;
        return builtin(state, argv);
    }
    if (!copy_state(&child, state))
        return 1;
    if (apply_assignments(&child, node, first, true)) {
        if (sh_is_builtin(argv[0])) {
            status = builtin(&child, argv);
            if (strcmp(argv[0], "cd") == 0 && status == 0) {
                const struct sh_var *cwd = sh_var_find(&child, "PWD");
                const struct sh_var *previous = sh_var_find(&child, "OLDPWD");

                if ((cwd && !sh_var_set(state, "PWD", cwd->value, true))
                    || (previous && !sh_var_set(state, "OLDPWD", previous->value, true)))
                    status = 1;
            }
        } else {
            status = run_external(&child, argv);
        }
    }
    sh_state_destroy(&child);
    return status;
}

static int command(struct sh_state *state, const struct sh_node *node)
{
    size_t first = 0;
    char **argv;
    int status = 1;

    if (node->redirs) {
        fprintf(stderr, "42sh: redirections are not implemented yet\n");
        return 2;
    }
    while (first < node->word_count) {
        char *name = assignment_name(node->words[first]);
        if (!name)
            break;
        free(name);
        first++;
    }
    if (first == node->word_count)
        return apply_assignments(state, node, first, false) ? 0 : 1;
    argv = calloc(node->word_count - first + 1, sizeof(*argv));
    if (!argv)
        return 1;
    for (size_t i = first; i < node->word_count; i++) {
        argv[i - first] = sh_expand_word(state, node->words[i]);
        if (!argv[i - first])
            goto end;
    }
    status = run_with_assignments(state, node, argv, first);

end:
    sh_env_free(argv);
    return status;
}

int sh_execute(struct sh_state *state, const struct sh_node *node)
{
    int status;

    if (!node)
        return state->last_status;
    if (node->kind == SH_COMMAND) {
        status = command(state, node);
    } else if (node->kind == SH_SEQUENCE || node->kind == SH_IF_AND || node->kind == SH_IF_OR) {
        status = sh_execute(state, node->left);
        if (!state->exit_requested && (node->kind == SH_SEQUENCE
            || (node->kind == SH_IF_AND && status == 0)
            || (node->kind == SH_IF_OR && status != 0)))
            status = sh_execute(state, node->right);
    } else {
        fputs("42sh: pipelines and background jobs are not implemented yet\n", stderr);
        status = 2;
    }
    state->last_status = status;
    return status;
}
