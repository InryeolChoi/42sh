#include "quote.h"

#include <ctype.h>
#include <string.h>

static const char *find_closing_quote(const char *text)
{
    while (*text && *text != '\'') {
        if (*text == '\\' && text[1])
            text++;
        text++;
    }
    return text;
}

const char *sh_dollar_quote_end(const char *text)
{
    text = find_closing_quote(text);
    return *text ? text + 1 : NULL;
}

static char read_number_escape(const char **text, int base, int limit)
{
    static const char digits[] = "0123456789abcdef";
    unsigned value = 0;

    for (; limit > 0 && **text; limit--, (*text)++) {
        const char *digit = strchr(digits, tolower((unsigned char)**text));

        if (!digit || digit - digits >= base)
            break;
        value = value * (unsigned)base + (unsigned)(digit - digits);
    }
    return (char)(unsigned char)value;
}

static char read_escape(const char **text)
{
    static const char letters[] = "abefnrtv\\'\"";
    static const char bytes[] = "\a\b\033\f\n\r\t\v\\'\"";
    const char *at = *text + 1;
    const char *letter = *at ? strchr(letters, *at) : NULL;

    if (letter) {
        *text = at + 1;
        return bytes[letter - letters];
    }
    if (*at >= '0' && *at <= '7') {
        *text = at;
        return read_number_escape(text, 8, 3);
    }
    if (*at == 'x' && isxdigit((unsigned char)at[1])) {
        *text = at + 1;
        return read_number_escape(text, 16, 2);
    }
    if (*at == 'c' && at[1] && at[1] != '\'') {
        char control = at[1];

        *text = at + 2;
        if (control == '\\' && at[2] == '\\')
            *text = at + 3;
        if (control == '?')
            return '\177';
        return (char)(toupper((unsigned char)control) & 0x1f);
    }
    (*text)++;
    return '\\';
}

bool sh_dollar_quote_next(const char **text, char *byte)
{
    if (!**text || **text == '\'')
        return false;
    if (**text != '\\') {
        *byte = *(*text)++;
        return true;
    }
    *byte = read_escape(text);
    if (*byte)
        return true;
    *text = find_closing_quote(*text);
    return false;
}
