#include "shell.h"
#include "options.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static bool name_start(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

bool sh_is_valid_name(const char *name)
{
    size_t i;

    if (!name || !name_start((unsigned char)name[0]))
        return false;
    for (i = 1; name[i] != '\0'; i++) {
        if (!name_start((unsigned char)name[i]) && (name[i] < '0' || name[i] > '9'))
            return false;
    }
    return true;
}

const struct sh_var *sh_var_find(const struct sh_state *state, const char *name)
{
    const struct sh_var *var;

    for (var = state->vars; var; var = var->next) {
        if (strcmp(var->name, name) == 0)
            return var;
    }
    return NULL;
}

const char *sh_var_value(const struct sh_state *state, const char *name, const char *fallback)
{
    const struct sh_var *variable = sh_var_find(state, name);

    if (variable && variable->has_value)
        return variable->value;
    return fallback;
}

static struct sh_var **var_link(struct sh_state *state, const char *name)
{
    struct sh_var **link = &state->vars;

    while (*link && strcmp((*link)->name, name) != 0)
        link = &(*link)->next;
    return link;
}

static void var_free(struct sh_var *var)
{
    free(var->name);
    free(var->value);
    free(var);
}

static bool var_add(struct sh_var **link, const char *name, char *value, bool exported)
{
    struct sh_var *var = calloc(1, sizeof(*var));

    if (!var)
        return false;
    var->name = strdup(name);
    if (!var->name) {
        free(var);
        return false;
    }
    var->value = value;
    var->exported = exported;
    var->has_value = true;
    *link = var;
    return true;
}

bool sh_var_set(struct sh_state *state, const char *name, const char *value, bool exported)
{
    struct sh_var **link;
    char *copy;

    if (!sh_is_valid_name(name))
        return false;
    exported = exported || sh_option_on(state, SH_ALLEXPORT);
    copy = strdup(value);
    if (!copy)
        return false;
    link = var_link(state, name);
    if (*link && (*link)->readonly) {
        free(copy);
        return false;
    }
    if (strcmp(name, "OPTIND") == 0)
        state->getopts_offset = 0;
    if (*link) {
        free((*link)->value);
        (*link)->value = copy;
        (*link)->has_value = true;
        (*link)->exported = (*link)->exported || exported;
        return true;
    }
    if (var_add(link, name, copy, exported))
        return true;
    free(copy);
    return false;
}

static struct sh_var *find_or_create_variable(struct sh_state *state, const char *name)
{
    struct sh_var **link;

    if (!sh_is_valid_name(name))
        return NULL;
    link = var_link(state, name);
    if (!*link) {
        if (!sh_var_set(state, name, "", false))
            return NULL;
        (*link)->has_value = false;
    }
    return *link;
}

bool sh_var_export(struct sh_state *state, const char *name)
{
    struct sh_var *var = find_or_create_variable(state, name);

    if (var)
        var->exported = true;
    return var != NULL;
}

bool sh_var_set_readonly(struct sh_state *state, const char *name)
{
    struct sh_var *var = find_or_create_variable(state, name);

    if (var)
        var->readonly = true;
    return var != NULL;
}

bool sh_var_is_writable(const struct sh_state *state, const char *name)
{
    const struct sh_var *var = sh_var_find(state, name);

    if (!var || !var->readonly)
        return true;
    fprintf(stderr, "42sh: %s: readonly variable\n", name);
    return false;
}

size_t sh_line_number(const struct sh_state *state)
{
    const char *text = state->command_line;
    size_t line = state->line ? state->line : 1;

    for (size_t i = 0; text && text[i] && i < state->command_begin; i++)
        line += text[i] == '\n';
    return line;
}

void sh_var_unset(struct sh_state *state, const char *name)
{
    struct sh_var **link = var_link(state, name);
    struct sh_var *var = *link;

    if (var && !var->readonly) {
        *link = var->next;
        var_free(var);
    }
}

bool sh_state_init(struct sh_state *state, char *const envp[])
{
    char parent[32];
    size_t i;

    *state = (struct sh_state){.pid = getpid(), .name = "42sh"};
    for (i = 0; envp && envp[i]; i++) {
        const char *equals = strchr(envp[i], '=');
        char *name;
        bool ok;

        if (!equals)
            continue;
        name = strndup(envp[i], (size_t)(equals - envp[i]));
        if (!name)
            goto failure;
        ok = !sh_is_valid_name(name) || sh_var_set(state, name, equals + 1, true);
        free(name);
        if (!ok)
            goto failure;
    }
    snprintf(parent, sizeof parent, "%ld", (long)getppid());
    sh_var_unset(state, "OPTIND");
    sh_var_unset(state, "PPID");
    if (!sh_var_set(state, "OPTIND", "1", false) || !sh_var_set(state, "PPID", parent, false))
        goto failure;
    return true;

failure:
    sh_state_destroy(state);
    return false;
}

void sh_state_destroy(struct sh_state *state)
{
    while (state->vars) {
        struct sh_var *next = state->vars->next;
        var_free(state->vars);
        state->vars = next;
    }
    sh_params_free(&state->params);
    *state = (struct sh_state){0};
}

void sh_params_free(struct sh_params *params)
{
    for (char **item = params->owned; item && *item; item++)
        free(*item);
    free(params->owned);
    *params = (struct sh_params){0};
}

bool sh_params_set(struct sh_params *params, char *const items[])
{
    struct sh_params copy = {0};

    while (items[copy.count])
        copy.count++;
    copy.owned = calloc(copy.count + 1, sizeof *copy.owned);
    if (!copy.owned)
        return false;
    copy.items = copy.owned;
    for (size_t i = 0; i < copy.count; i++) {
        copy.owned[i] = strdup(items[i]);
        if (!copy.owned[i]) {
            sh_params_free(&copy);
            return false;
        }
    }
    sh_params_free(params);
    *params = copy;
    return true;
}

static char *env_entry(const struct sh_var *var)
{
    size_t name_length = strlen(var->name);
    size_t value_length = strlen(var->value);
    char *entry;

    if (name_length > SIZE_MAX - value_length || name_length + value_length > SIZE_MAX - 2)
        return NULL;
    entry = malloc(name_length + value_length + 2);
    if (!entry)
        return NULL;
    memcpy(entry, var->name, name_length);
    entry[name_length] = '=';
    memcpy(entry + name_length + 1, var->value, value_length + 1);
    return entry;
}

char **sh_env_build(const struct sh_state *state)
{
    const struct sh_var *var;
    size_t count = 0;
    size_t i = 0;
    char **env;

    for (var = state->vars; var; var = var->next) {
        if (var->exported && var->has_value)
            count++;
    }
    if (count >= SIZE_MAX / sizeof(*env))
        return NULL;
    env = calloc(count + 1, sizeof(*env));
    if (!env)
        return NULL;
    for (var = state->vars; var; var = var->next) {
        if (!var->exported || !var->has_value)
            continue;
        env[i] = env_entry(var);
        if (!env[i]) {
            sh_env_free(env);
            return NULL;
        }
        i++;
    }
    return env;
}

void sh_env_free(char **envp)
{
    size_t i;

    if (!envp)
        return;
    for (i = 0; envp[i]; i++)
        free(envp[i]);
    free(envp);
}
