#ifndef FATAL_SIGNAL_H
#define FATAL_SIGNAL_H

#include <stdbool.h>

void sh_fatal_signals_catch(void (*end_shell)(int signal));
void sh_fatal_signals_release(void);
bool sh_fatal_signal_is_caught(int signal);
int sh_fatal_signal_received(void);
void sh_fatal_signal_wait_begin(void);
void sh_fatal_signal_wait_end(void);

#endif
