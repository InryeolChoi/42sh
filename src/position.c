#include "position.h"

#include <string.h>

static bool is_same_word(const char *word, size_t length, const char *name)
{
    return strlen(name) == length && memcmp(word, name, length) == 0;
}

static bool is_reserved(const char *word, size_t length)
{
    static const char *const names[] = {
        "!", "{", "}", "if", "then", "elif", "else", "fi", "while", "until", "for",
        "do", "done", "case", "esac",
    };

    for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
        if (is_same_word(word, length, names[i]))
            return true;
    }
    return false;
}

bool sh_is_reserved_word(const char *word)
{
    return is_reserved(word, strlen(word)) || strcmp(word, "in") == 0;
}

static bool is_assignment(const char *word, size_t length)
{
    for (size_t i = 0; i < length; i++) {
        char c = word[i];

        if (c == '=')
            return i > 0;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'
                || (i > 0 && c >= '0' && c <= '9')))
            return false;
    }
    return false;
}

enum sh_role sh_position_word_role(const struct sh_position *position,
    const char *word, size_t length)
{
    bool found = false;

    if (position->operand)
        return SH_ROLE_OTHER;
    switch (position->part) {
    case SH_PART_NONE:
        if (position->first && is_reserved(word, length))
            return SH_ROLE_RESERVED;
        return position->command ? SH_ROLE_NAME : SH_ROLE_OTHER;
    case SH_PART_CASE_IN:
        found = is_same_word(word, length, "in");
        break;
    case SH_PART_PATTERN:
        found = position->first && is_same_word(word, length, "esac");
        break;
    case SH_PART_FOR_IN:
        found = is_same_word(word, length, "in") || is_same_word(word, length, "do");
        break;
    case SH_PART_SUBJECT:
    case SH_PART_VARIABLE:
        break;
    }
    return found ? SH_ROLE_RESERVED : SH_ROLE_OTHER;
}

static void begin_command(struct sh_position *position)
{
    position->part = SH_PART_NONE;
    position->first = true;
    position->command = true;
}

static void begin_pattern(struct sh_position *position)
{
    position->part = SH_PART_PATTERN;
    position->first = true;
    position->command = false;
}

static void end_case(struct sh_position *position)
{
    if (position->cases > 0)
        position->cases--;
    begin_command(position);
}

static void pass_reserved_word(struct sh_position *position, const char *word,
    size_t length)
{
    begin_command(position);
    if (is_same_word(word, length, "esac"))
        end_case(position);
    else if (is_same_word(word, length, "case"))
        position->part = SH_PART_SUBJECT;
    else if (is_same_word(word, length, "for"))
        position->part = SH_PART_VARIABLE;
    position->cases += position->part == SH_PART_SUBJECT;
}

void sh_position_pass_word(struct sh_position *position, const char *word,
    size_t length, bool number)
{
    enum sh_role role = sh_position_word_role(position, word, length);

    if (number)
        return;
    if (position->operand) {
        position->operand = false;
        return;
    }
    switch (position->part) {
    case SH_PART_NONE:
        if (role == SH_ROLE_RESERVED) {
            pass_reserved_word(position, word, length);
            return;
        }
        if (!is_assignment(word, length))
            position->command = false;
        break;
    case SH_PART_SUBJECT:
        position->part = SH_PART_CASE_IN;
        break;
    case SH_PART_CASE_IN:
        begin_pattern(position);
        return;
    case SH_PART_PATTERN:
        if (role == SH_ROLE_RESERVED) {
            end_case(position);
            return;
        }
        break;
    case SH_PART_VARIABLE:
        position->part = SH_PART_FOR_IN;
        break;
    case SH_PART_FOR_IN:
        begin_command(position);
        if (is_same_word(word, length, "do"))
            return;
        position->command = false;
        break;
    }
    position->first = false;
}

void sh_position_pass_operator(struct sh_position *position, enum sh_token_kind kind)
{
    switch (kind) {
    case SH_IN:
    case SH_OUT:
    case SH_APPEND:
    case SH_HEREDOC:
    case SH_HEREDOC_STRIP:
    case SH_DUP_IN:
    case SH_DUP_OUT:
    case SH_CLOBBER:
    case SH_READ_WRITE:
        position->operand = true;
        position->first = false;
        return;
    case SH_NEWLINE:
        position->operand = false;
        if (position->part != SH_PART_NONE)
            return;
        break;
    case SH_OPEN:
    case SH_PIPE:
        position->operand = false;
        if (position->part == SH_PART_PATTERN) {
            position->first = false;
            return;
        }
        break;
    case SH_DSEMI:
    case SH_FALL_THROUGH:
        position->operand = false;
        if (position->cases > 0) {
            begin_pattern(position);
            return;
        }
        break;
    default:
        position->operand = false;
        break;
    }
    begin_command(position);
}

bool sh_position_in_pattern(const struct sh_position *position)
{
    return position->part == SH_PART_PATTERN;
}
