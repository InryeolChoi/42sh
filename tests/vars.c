#include "shell.h"

#include <assert.h>
#include <string.h>

int main(void)
{
    char *initial[] = {"PATH=/bin", "EMPTY=", "EQUALS=a=b", "bad-name=ignore", NULL};
    struct sh_state state;
    char **env;

    assert(sh_state_init(&state, initial));
    assert(!sh_var_find(&state, "bad-name"));
    assert(!sh_is_valid_name("1X"));
    assert(sh_is_valid_name("_x2"));
    assert(strcmp(sh_var_find(&state, "EQUALS")->value, "a=b") == 0);
    assert(sh_var_set(&state, "PATH", "/usr/bin", false));
    assert(sh_var_find(&state, "PATH")->exported);
    assert(sh_var_set(&state, "LOCAL", "value", false));
    sh_var_unset(&state, "EQUALS");
    sh_var_unset(&state, "missing");
    env = sh_env_build(&state);
    assert(env != NULL);
    assert(strcmp(env[0], "PATH=/usr/bin") == 0);
    assert(strcmp(env[1], "EMPTY=") == 0);
    assert(env[2] == NULL);
    sh_var_unset(&state, "PATH");
    assert(strcmp(env[0], "PATH=/usr/bin") == 0);
    sh_env_free(env);
    sh_state_destroy(&state);
    assert(state.vars == NULL);
    return 0;
}
