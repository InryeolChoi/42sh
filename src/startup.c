#include "startup.h"
#include "heredoc.h"
#include "script.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static bool set_default(struct sh_state *state, const char *name, const char *value)
{
    return sh_var_find(state, name) || sh_var_set(state, name, value, false);
}

/* Where the standard utilities are. */
static bool set_path(struct sh_state *state)
{
    size_t size = confstr(_CS_PATH, NULL, 0);
    char *path = size > 0 ? malloc(size) : NULL;
    bool ok = !size || (path && confstr(_CS_PATH, path, size) == size);

    ok = ok && set_default(state, "PATH", size ? path : "/usr/bin:/bin");
    free(path);
    return ok;
}

bool sh_startup_variables(struct sh_state *state)
{
    sh_var_unset(state, "IFS");
    if (!sh_var_set(state, "IFS", " \t\n", false) || !set_path(state)
        || !set_default(state, "PS4", "+ "))
        return false;
    return !state->interactive
        || (set_default(state, "PS1", "42sh$ ") && set_default(state, "PS2", "> "));
}

void sh_startup_file(struct sh_state *state)
{
    const struct sh_var *variable = sh_var_find(state, "ENV");
    char *path;

    /* With the rights of someone else, it could be used against them. */
    if (!variable || !variable->has_value || !*variable->value
        || getuid() != geteuid() || getgid() != getegid())
        return;
    path = sh_expand_heredoc(state, variable->value);
    if (path && access(path, F_OK) == 0)
        sh_source_file(state, path);
    free(path);
}
