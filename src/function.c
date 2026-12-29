#include "function.h"

#include <stdlib.h>
#include <string.h>

static struct sh_function *functions;

static struct sh_function **find_function_link(const char *name)
{
    struct sh_function **link = &functions;

    while (*link && strcmp((*link)->name, name) < 0)
        link = &(*link)->next;
    return link;
}

const struct sh_function *sh_function_find(const char *name)
{
    const struct sh_function *function = *find_function_link(name);

    return function && strcmp(function->name, name) == 0 ? function : NULL;
}

const char *sh_function_name(size_t index)
{
    const struct sh_function *function = functions;

    while (function && index-- > 0)
        function = function->next;
    return function ? function->name : NULL;
}

struct sh_function *sh_function_acquire(const char *name)
{
    struct sh_function *function = *find_function_link(name);

    if (!function || strcmp(function->name, name) != 0)
        return NULL;
    function->uses++;
    return function;
}

void sh_function_release(struct sh_function *function)
{
    if (--function->uses > 0)
        return;
    sh_node_free(function->body);
    free(function->name);
    free(function->source);
    free(function);
}

bool sh_function_unset(const char *name)
{
    struct sh_function **link = find_function_link(name);
    struct sh_function *function = *link;

    if (!function || strcmp(function->name, name) != 0)
        return false;
    *link = function->next;
    sh_function_release(function);
    return true;
}

bool sh_function_define(const char *name, struct sh_node *body, const char *source,
    size_t line)
{
    struct sh_function *function = calloc(1, sizeof *function);
    struct sh_function **link;

    if (function) {
        function->name = strdup(name);
        function->source = strdup(source);
    }
    if (!function || !function->name || !function->source) {
        if (function) {
            free(function->name);
            free(function->source);
        }
        free(function);
        return false;
    }
    body->references++;
    function->body = body;
    function->line = line;
    function->uses = 1;
    sh_function_unset(name);
    link = find_function_link(name);
    function->next = *link;
    *link = function;
    return true;
}

void sh_function_destroy(void)
{
    while (functions)
        sh_function_unset(functions->name);
}
