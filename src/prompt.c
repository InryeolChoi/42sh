#include "prompt.h"
#include "heredoc.h"
#include "options.h"
#include "sh_history.h"

#include <stdlib.h>
#include <string.h>

static char *insert_command_number(const char *text)
{
    char number[32];
    size_t size = 1;
    char *result;
    char *end;

    snprintf(number, sizeof number, "%d", sh_history_next_number());
    for (const char *at = text; *at; at++) {
        if (*at == '!')
            size += strlen(number);
        else
            size++;
    }
    result = malloc(size);
    if (!result)
        return NULL;
    end = result;
    for (; *text; text++) {
        if (*text != '!') {
            *end++ = *text;
        } else if (text[1] == '!') {
            *end++ = '!';
            text++;
        } else {
            end = stpcpy(end, number);
        }
    }
    *end = '\0';
    return result;
}

char *sh_prompt(struct sh_state *state, const char *name)
{
    const struct sh_var *variable = sh_var_find(state, name);
    unsigned options = state->options;
    int status = state->last_status;
    char *raw;
    char *text;

    if (!variable || !variable->has_value)
        return strdup("");
    raw = strdup(variable->value);
    if (!raw)
        return NULL;
    state->options &= ~(unsigned)SH_XTRACE;
    text = sh_expand_heredoc(state, raw);
    state->options = options;
    state->last_status = status;
    if (!text)
        return raw;
    free(raw);
    if (strcmp(name, "PS1") == 0) {
        raw = insert_command_number(text);
        free(text);
        text = raw;
    }
    return text;
}
