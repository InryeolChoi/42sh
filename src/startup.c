#include "startup.h"
#include "heredoc.h"
#include "script.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static bool set_if_unset(struct sh_state *state, const char *name, const char *value)
{
    return sh_var_find(state, name) || sh_var_set(state, name, value, false);
}

static bool set_default_path(struct sh_state *state)
{
    size_t size = confstr(_CS_PATH, NULL, 0);
    char *path;
    bool ok;

    if (size == 0)
        return set_if_unset(state, "PATH", "/usr/bin:/bin");
    path = malloc(size);
    ok = path && confstr(_CS_PATH, path, size) == size && set_if_unset(state, "PATH", path);
    free(path);
    return ok;
}

bool sh_startup_variables(struct sh_state *state)
{
    sh_var_unset(state, "IFS");
    if (!sh_var_set(state, "IFS", " \t\n", false) || !set_default_path(state)
        || !set_if_unset(state, "PS4", "+ "))
        return false;
    return !state->interactive
        || (set_if_unset(state, "PS1", "42sh$ ") && set_if_unset(state, "PS2", "> "));
}

void sh_startup_file(struct sh_state *state)
{
    const struct sh_var *variable = sh_var_find(state, "ENV");
    char *path;

    if (!variable || !variable->has_value || !*variable->value
        || getuid() != geteuid() || getgid() != getegid())
        return;
    path = sh_expand_heredoc(state, variable->value);
    if (path && access(path, F_OK) == 0)
        sh_source_file(state, path);
    free(path);
}
