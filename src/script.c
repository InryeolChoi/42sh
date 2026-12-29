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

/* Run the text as if it stood here. What is wrong with it ends some shells. */
static int run_text(struct sh_state *state, const char *text, size_t first_line, bool echoed)
{
    return sh_eval_source(state, text, first_line, echoed) ? state->last_status
                                                   : state->last_status | SH_SPECIAL_ERROR;
}

int sh_eval_builtin(struct sh_state *state, char *const argv[])
{
    size_t first = argv[1] && strcmp(argv[1], "--") == 0 ? 2 : 1;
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
    status = run_text(state, text, sh_line_number(state), true);
    free(text);
    return status;
}

static bool readable_file(const char *path)
{
    struct stat info;

    return stat(path, &info) == 0 && !S_ISDIR(info.st_mode) && access(path, R_OK) == 0;
}

/* The path to read: a name without a slash is searched in PATH. Null if there is none. */
static char *find_script(const struct sh_state *state, const char *name)
{
    const struct sh_var *variable = sh_var_find(state, "PATH");
    const char *path = variable && variable->has_value ? variable->value : "";

    if (strchr(name, '/'))
        return strdup(name);
    for (;;) {
        size_t length = strcspn(path, ":");
        size_t size = length + strlen(name) + 3;
        char *full = malloc(size);

        if (!full)
            return NULL;
        snprintf(full, size, "%.*s/%s", length ? (int)length : 1, length ? path : ".", name);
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

    if (!text)
        return 1 | SH_SPECIAL_ERROR;
    /* A return ends the script as it does a function. */
    state->functions++;
    status = run_text(state, text, 1, false);
    state->functions--;
    if (state->jump == SH_JUMP_RETURN)
        state->jump = SH_JUMP_NONE;
    free(text);
    return status;
}

int sh_source_builtin(struct sh_state *state, char *const argv[])
{
    size_t first = argv[1] && strcmp(argv[1], "--") == 0 ? 2 : 1;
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
        return 1 | SH_SPECIAL_ERROR;
    }
    /* Without arguments it sees, and can set, those of its caller. */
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
