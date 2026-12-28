#include "builtins.h"

#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *lookup(const struct sh_state *state, const char *name)
{
    const struct sh_var *var = sh_var_find(state, name);

    return var ? var->value : NULL;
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
        fputs(argv[i], stdout);
        if (argv[++i])
            putchar(' ');
    }
    if (newline)
        putchar('\n');
    return ferror(stdout) ? 1 : 0;
}

static int exit_builtin(struct sh_state *state, char *const argv[])
{
    char *end;
    intmax_t value;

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
    if (argv[2])
        return diagnostic("exit", "too many arguments");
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

static int cd_builtin(struct sh_state *state, char *const argv[])
{
    size_t i = 1;
    const char *target;
    bool print_path;
    char *old_path;
    char *new_path;
    int status = 0;

    while (argv[i] && argv[i][0] == '-' && argv[i][1]) {
        if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        }
        if (strspn(argv[i] + 1, "LP") != strlen(argv[i] + 1))
            return diagnostic("cd", "invalid option");
        i++;
    }
    if (argv[i] && argv[i + 1])
        return diagnostic("cd", "too many arguments");
    print_path = argv[i] && strcmp(argv[i], "-") == 0;
    target = argv[i] && !print_path ? argv[i] : lookup(state, print_path ? "OLDPWD" : "HOME");
    if (!target || !*target)
        return diagnostic("cd", print_path ? "OLDPWD is not set" : "HOME is not set");
    old_path = current_directory();
    if (chdir(target) != 0) {
        status = diagnostic("cd", strerror(errno));
        free(old_path);
        return status;
    }
    new_path = current_directory();
    if (!new_path)
        status = diagnostic("cd", strerror(errno));
    if (old_path && !sh_var_set(state, "OLDPWD", old_path, true))
        status = 1;
    if (new_path && !sh_var_set(state, "PWD", new_path, true))
        status = 1;
    if (new_path && print_path)
        puts(new_path);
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

static void print_value(const char *value)
{
    putchar('\'');
    while (*value) {
        if (*value == '\'')
            fputs("'\\''", stdout);
        else
            putchar((unsigned char)*value);
        value++;
    }
    putchar('\'');
}

static int list_variables(const struct sh_state *state, bool exported_only)
{
    size_t count = 0;
    size_t i = 0;
    const struct sh_var *var;
    const struct sh_var **sorted;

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
        if (exported_only && !sorted[i]->exported)
            continue;
        if (exported_only)
            fputs("export ", stdout);
        printf("%s=", sorted[i]->name);
        print_value(sorted[i]->value);
        putchar('\n');
    }
    free(sorted);
    return ferror(stdout) ? 1 : 0;
}

static int export_builtin(struct sh_state *state, char *const argv[])
{
    size_t first = 1;
    int status = 0;

    if (!argv[1] || (strcmp(argv[1], "-p") == 0 && !argv[2]))
        return list_variables(state, true);
    if (strcmp(argv[1], "--") == 0)
        first++;
    for (size_t i = first; argv[i]; i++) {
        const char *equals = strchr(argv[i], '=');
        char *name = equals ? strndup(argv[i], (size_t)(equals - argv[i])) : strdup(argv[i]);
        const char *value = name && !equals ? lookup(state, name) : NULL;

        if (!name || !sh_var_set(state, name, equals ? equals + 1 : (value ? value : ""), true))
            status = diagnostic("export", name && !sh_name_valid(name) ? "invalid name" : "out of memory");
        free(name);
    }
    return status;
}

static int unset_builtin(struct sh_state *state, char *const argv[])
{
    size_t i = 1;
    int status = 0;

    if (argv[1] && strcmp(argv[1], "--") == 0)
        i++;
    for (; argv[i]; i++) {
        if (sh_name_valid(argv[i]))
            sh_var_unset(state, argv[i]);
        else
            status = diagnostic("unset", "invalid name");
    }
    return status;
}

static char *locate(const struct sh_state *state, const char *name)
{
    struct stat info;
    const char *path = lookup(state, "PATH");

    if (strchr(name, '/')) {
        if (access(name, X_OK) == 0 && stat(name, &info) == 0 && S_ISREG(info.st_mode))
            return strdup(name);
        return NULL;
    }
    if (!path)
        path = "/usr/bin:/bin";
    for (;;) {
        const char *separator = strchr(path, ':');
        size_t length = separator ? (size_t)(separator - path) : strlen(path);
        const char *directory = length ? path : ".";
        size_t prefix = length ? length : 1;
        size_t name_size = strlen(name);
        char *full;

        if (prefix > SIZE_MAX - name_size || prefix + name_size > SIZE_MAX - 2)
            return NULL;
        full = malloc(prefix + name_size + 2);
        if (!full)
            return NULL;
        memcpy(full, directory, prefix);
        full[prefix] = '/';
        memcpy(full + prefix + 1, name, name_size + 1);
        if (access(full, X_OK) == 0 && stat(full, &info) == 0 && S_ISREG(info.st_mode))
            return full;
        free(full);
        if (!separator)
            return NULL;
        path = separator + 1;
    }
}

static int type_builtin(const struct sh_state *state, char *const argv[])
{
    int status = 0;
    size_t first = 1;

    if (argv[1] && strcmp(argv[1], "--") == 0)
        first++;
    if (!argv[first])
        return diagnostic("type", "missing operand");
    for (size_t i = first; argv[i]; i++) {
        if (sh_is_builtin(argv[i])) {
            printf("%s is a shell builtin\n", argv[i]);
        } else {
            char *path = locate(state, argv[i]);
            if (path)
                printf("%s is %s\n", argv[i], path);
            else {
                fprintf(stderr, "42sh: type: %s: not found\n", argv[i]);
                status = 1;
            }
            free(path);
        }
    }
    return status;
}

bool sh_is_builtin(const char *name)
{
    static const char *const commands[] = {"cd", "echo", "exit", "export", "set", "type", "unset"};

    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
        if (strcmp(name, commands[i]) == 0)
            return true;
    }
    return false;
}

int sh_run_builtin(struct sh_state *state, char *const argv[])
{
    if (strcmp(argv[0], "cd") == 0)
        return cd_builtin(state, argv);
    if (strcmp(argv[0], "echo") == 0)
        return echo_builtin(argv);
    if (strcmp(argv[0], "exit") == 0)
        return exit_builtin(state, argv);
    if (strcmp(argv[0], "export") == 0)
        return export_builtin(state, argv);
    if (strcmp(argv[0], "set") == 0)
        return argv[1] ? diagnostic("set", "options are not available yet") : list_variables(state, false);
    if (strcmp(argv[0], "type") == 0)
        return type_builtin(state, argv);
    return unset_builtin(state, argv);
}
