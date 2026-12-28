#include "editor.h"

#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <readline/readline.h>

static volatile sig_atomic_t interrupted;
static char *ready_line;
static bool ready;

void sh_editor_interrupt(int signum)
{
    (void)signum;
    interrupted = 1;
}

bool sh_editor_take_interrupt(void)
{
    if (!interrupted)
        return false;
    interrupted = 0;
    return true;
}

static void receive(char *line)
{
    ready_line = line;
    ready = true;
    rl_callback_handler_remove();
}

static ssize_t copy_line(char **line, size_t *capacity)
{
    size_t length = strlen(ready_line);
    char *memory;

    if (length > (size_t)SSIZE_MAX - 1 || length >= SIZE_MAX - 1) {
        errno = EOVERFLOW;
        return -1;
    }
    if (*capacity < length + 2) {
        memory = realloc(*line, length + 2);
        if (!memory)
            return -1;
        *line = memory;
        *capacity = length + 2;
    }
    memcpy(*line, ready_line, length);
    (*line)[length++] = '\n';
    (*line)[length] = '\0';
    return (ssize_t)length;
}

ssize_t sh_editor_getline(char **line, size_t *capacity, bool continued)
{
    struct pollfd input = {.fd = STDIN_FILENO, .events = POLLIN};
    ssize_t result = -1;

    ready = false;
    ready_line = NULL;
    rl_catch_signals = 0;
    rl_outstream = stderr;
    rl_callback_handler_install(continued ? "> " : "42sh$ ", receive);
    while (!interrupted && !ready) {
        if (poll(&input, 1, -1) < 0) {
            if (errno != EINTR)
                break;
        } else if (input.revents & (POLLIN | POLLHUP)) {
            rl_callback_read_char();
        } else if (input.revents & (POLLERR | POLLNVAL)) {
            errno = EIO;
            break;
        }
    }
    if (!ready) {
        rl_free_line_state();
        rl_callback_handler_remove();
    }
    if (sh_editor_take_interrupt()) {
        fputc('\n', stderr);
        result = SH_EDITOR_INTERRUPTED;
    } else if (ready_line) {
        result = copy_line(line, capacity);
    }
    free(ready_line);
    return result;
}
