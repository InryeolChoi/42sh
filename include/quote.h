#ifndef QUOTE_H
#define QUOTE_H

#include <stdbool.h>

/*
 * Dollar-single-quotes, $'...', in which backslash escapes stand for other bytes. Both
 * functions start behind the opening quote.
 */

/* Behind the closing quote, or null if there is none. */
const char *sh_dollar_quote_end(const char *text);

/*
 * Take the next byte. False at the closing quote or the end of the input, where *text then
 * is. A null byte ends the value: what follows it up to the quote is dropped.
 */
bool sh_dollar_quote_next(const char **text, char *byte);

#endif
