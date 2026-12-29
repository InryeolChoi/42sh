#ifndef QUOTE_H
#define QUOTE_H

#include <stdbool.h>

const char *sh_dollar_quote_end(const char *text);

bool sh_dollar_quote_next(const char **text, char *byte);

#endif
