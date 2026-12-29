#ifndef SIGNALS_H
#define SIGNALS_H

#define SH_SIGNAL_LIMIT 65

const char *sh_signal_name(int number);

int sh_signal_number(const char *text);

#endif
