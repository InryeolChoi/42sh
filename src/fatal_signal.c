#include "fatal_signal.h"

#include <signal.h>
#include <stddef.h>
#include <unistd.h>

static const int fatal_signals[] = {
    SIGHUP, SIGINT, SIGQUIT, SIGPIPE, SIGALRM, SIGTERM, SIGUSR1, SIGUSR2,
};
#define FATAL_SIGNAL_COUNT (sizeof fatal_signals / sizeof *fatal_signals)

static volatile sig_atomic_t received_signal;
static volatile sig_atomic_t shell_is_waiting;
static void (*end_shell_by_signal)(int signal);
static pid_t shell_pid;

static void set_default_action(int signal)
{
    struct sigaction action = {.sa_handler = SIG_DFL};

    sigemptyset(&action.sa_mask);
    sigaction(signal, &action, NULL);
}

static void receive_fatal_signal(int signal)
{
    if (getpid() != shell_pid) {
        set_default_action(signal);
        raise(signal);
        return;
    }
    if (shell_is_waiting) {
        shell_is_waiting = 0;
        end_shell_by_signal(signal);
    }
    received_signal = signal;
}

bool sh_fatal_signal_is_caught(int signal)
{
    struct sigaction action;

    return sigaction(signal, NULL, &action) == 0 && action.sa_handler == receive_fatal_signal;
}

void sh_fatal_signals_catch(void (*end_shell)(int signal))
{
    struct sigaction catching = {.sa_handler = receive_fatal_signal};

    sigemptyset(&catching.sa_mask);
    end_shell_by_signal = end_shell;
    shell_pid = getpid();
    for (size_t i = 0; i < FATAL_SIGNAL_COUNT; i++) {
        struct sigaction current;

        if (sigaction(fatal_signals[i], NULL, &current) == 0 && current.sa_handler == SIG_DFL)
            sigaction(fatal_signals[i], &catching, NULL);
    }
}

void sh_fatal_signals_release(void)
{
    for (size_t i = 0; i < FATAL_SIGNAL_COUNT; i++) {
        if (sh_fatal_signal_is_caught(fatal_signals[i]))
            set_default_action(fatal_signals[i]);
    }
    received_signal = 0;
    shell_is_waiting = 0;
}

int sh_fatal_signal_received(void)
{
    return received_signal;
}

void sh_fatal_signal_wait_begin(void)
{
    shell_is_waiting = 1;
    if (received_signal) {
        shell_is_waiting = 0;
        end_shell_by_signal(received_signal);
    }
}

void sh_fatal_signal_wait_end(void)
{
    shell_is_waiting = 0;
}
