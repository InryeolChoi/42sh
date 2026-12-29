#ifndef POSITION_H
#define POSITION_H

#include "shell.h"

/*
 * Follow the tokens of a source to tell what a word is where it stands, without
 * parsing: the name of a command, a reserved word, or neither. Lists inside a
 * word, as in $(...), need a position of their own.
 */

enum sh_role { SH_ROLE_NAME, SH_ROLE_RESERVED, SH_ROLE_OTHER };

struct sh_position {
    bool first;   /* Nothing of the command yet: a reserved word can stand here. */
    bool command; /* The name of the command is still to come. */
    bool operand; /* The next word belongs to a redirection. */
    enum {
        SH_PART_NONE, SH_PART_SUBJECT, SH_PART_CASE_IN, SH_PART_PATTERN,
        SH_PART_VARIABLE, SH_PART_FOR_IN
    } part; /* Of a case or for, up to where commands may follow. */
    unsigned cases; /* Open ones. */
};

#define SH_POSITION_START {.first = true, .command = true}

bool sh_reserved_word(const char *word);

/* What a word would be here. An assignment has the role of a name. */
enum sh_role sh_position_role(const struct sh_position *position,
    const char *word, size_t length);

/*
 * Go past a word. number: it is digits that touch a redirection operator, and
 * so no word of the command.
 */
void sh_position_word(struct sh_position *position, const char *word,
    size_t length, bool number);

/* Go past an operator. */
void sh_position_operator(struct sh_position *position, enum sh_token_kind kind);

/* Would a ")" here end a pattern of a case? */
bool sh_position_in_pattern(const struct sh_position *position);

#endif
