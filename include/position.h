#ifndef POSITION_H
#define POSITION_H

#include "shell.h"

enum sh_role { SH_ROLE_NAME, SH_ROLE_RESERVED, SH_ROLE_OTHER };

struct sh_position {
    bool first;
    bool command;
    bool operand;
    enum {
        SH_PART_NONE, SH_PART_SUBJECT, SH_PART_CASE_IN, SH_PART_PATTERN,
        SH_PART_VARIABLE, SH_PART_FOR_IN
    } part;
    unsigned cases;
};

#define SH_POSITION_START {.first = true, .command = true}

bool sh_is_reserved_word(const char *word);

enum sh_role sh_position_word_role(const struct sh_position *position,
    const char *word, size_t length);

void sh_position_pass_word(struct sh_position *position, const char *word,
    size_t length, bool number);

void sh_position_pass_operator(struct sh_position *position, enum sh_token_kind kind);

bool sh_position_in_pattern(const struct sh_position *position);

#endif
