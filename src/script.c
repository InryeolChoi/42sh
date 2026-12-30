#include "script.h"
#include "builtins.h"
#include "compound.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define NOT_FOUND 127
#define NOT_RUNNABLE 126

char *sh_script_read(const char *path, int *status)
{
    FILE *file = fopen(path, "r");
    size_t used = 0;
    size_t capacity = 4096;
    char *text = malloc(capacity);
    const char *problem = NULL;

    *status = NOT_RUNNABLE;
    if (!file) {
        problem = strerror(errno);
        *status = errno == ENOENT ? NOT_FOUND : NOT_RUNNABLE;
    }
    errno = 0;
    while (text && !problem) {
        size_t length = fread(text + used, 1, capacity - used - 1, file);
        char *grown;

        used += length;
        if (length == 0) {
            if (ferror(file))
                problem = strerror(errno);
            break;
        }
        if (capacity - used > 1)
            continue;
        capacity *= 2;
        grown = realloc(text, capacity);
        if (!grown)
            free(text);
        text = grown;
    }
    if (file)
        fclose(file);
    if (!text)
        problem = "out of memory";
    else if (!problem && memchr(text, '\0', used))
        problem = "cannot execute binary file";
    if (problem) {
        fprintf(stderr, "42sh: %s: %s\n", path, problem);
        free(text);
        return NULL;
    }
    text[used] = '\0';
    return text;
}

static int run_script_text(struct sh_state *state, const char *text, size_t first_line, bool echoed)
{
    if (!sh_eval_source(state, text, first_line, echoed))
        return state->last_status | SH_SPECIAL_ERROR | SH_UNREAD_COMMANDS;
    return state->last_status;
}

int sh_eval_builtin(struct sh_state *state, char *const argv[])
{
    size_t first = sh_first_operand(argv);
    size_t length = 1;
    char *text;
    char *end;
    int status;

    for (size_t i = first; argv[i]; i++)
        length += strlen(argv[i]) + 1;
    text = malloc(length);
    if (!text) {
        fputs("42sh: eval: out of memory\n", stderr);
        return 1;
    }
    end = text;
    *end = '\0';
    for (size_t i = first; argv[i]; i++) {
        if (i > first)
            *end++ = ' ';
        end = stpcpy(end, argv[i]);
    }
    status = run_script_text(state, text, sh_line_number(state), true);
    free(text);
    return status;
}

static bool readable_file(const char *path)
{
    struct stat info;

    return stat(path, &info) == 0 && !S_ISDIR(info.st_mode) && access(path, R_OK) == 0;
}

static char *find_script(const struct sh_state *state, const char *name)
{
    const char *path = sh_var_value(state, "PATH", "");

    if (strchr(name, '/'))
        return strdup(name);
    for (;;) {
        size_t length = strcspn(path, ":");
        size_t size = length + strlen(name) + 3;
        char *full = malloc(size);

        if (!full)
            return NULL;
        if (length == 0)
            snprintf(full, size, "./%s", name);
        else
            snprintf(full, size, "%.*s/%s", (int)length, path, name);
        if (readable_file(full))
            return full;
        free(full);
        if (!path[length])
            return NULL;
        path += length + 1;
    }
}

int sh_source_file(struct sh_state *state, const char *path)
{
    int status;
    char *text = sh_script_read(path, &status);

    if (!text) {
        if (state->started_interactive && access(path, R_OK) == 0)
            return 1;
        return 1 | SH_SPECIAL_ERROR | SH_UNREAD_COMMANDS;
    }
    state->function_depth++;
    status = run_script_text(state, text, 1, false);
    state->function_depth--;
    if (state->jump == SH_JUMP_RETURN)
        state->jump = SH_JUMP_NONE;
    free(text);
    return status;
}

int sh_source_builtin(struct sh_state *state, char *const argv[])
{
    size_t first = sh_first_operand(argv);
    struct sh_params outer = state->params;
    char *path;
    int status;

    if (!argv[first]) {
        fputs("usage: . file [argument ...]\n", stderr);
        return 2 | SH_SPECIAL_ERROR;
    }
    path = find_script(state, argv[first]);
    if (!path) {
        fprintf(stderr, "42sh: .: %s: not found\n", argv[first]);
        return 1 | SH_SPECIAL_ERROR | SH_UNREAD_COMMANDS;
    }
    if (argv[first + 1]) {
        state->params = (struct sh_params){.items = (char **)argv + first + 1};
        while (state->params.items[state->params.count])
            state->params.count++;
    }
    status = sh_source_file(state, path);
    free(path);
    if (argv[first + 1]) {
        sh_params_free(&state->params);
        state->params = outer;
    }
    return status;
}
