#ifndef SIGNALS_H
#define SIGNALS_H

/* Greater than every number in the table. */
#define SH_SIGNAL_LIMIT 65

/* The name without SIG, or null if there is no such signal. */
const char *sh_signal_name(int number);

/* The number for a name, with or without SIG, or for a number. -1 if unknown. */
int sh_signal_number(const char *text);

#endif
