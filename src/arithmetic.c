#include "arithmetic.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

/* How deep an expression may nest, and how deep the value of a variable may
   be evaluated. */
#define MAX_DEPTH 64

/* A value, and the variable it came from when it has one. */
struct value {
    intmax_t number;
    const char *name; /* The name of the variable, when the value is one. */
    size_t length;
};

struct parser {
    const struct sh_state *state;
    struct sh_state *assignable; /* Null when nothing may be changed. */
    const char *input;
    const char *error;
    unsigned depth;
};

static bool parse_expression(struct parser *p, bool evaluate, struct value *out);

static void skip_space(struct parser *p)
{
    while (isspace((unsigned char)*p->input))
        p->input++;
}

static bool letter(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static bool digit(unsigned char c)
{
    return c >= '0' && c <= '9';
}

static bool name_start(unsigned char c)
{
    return letter(c) || c == '_';
}

static bool name_char(unsigned char c, bool first)
{
    return letter(c) || c == '_' || (!first && digit(c));
}

/* The size of a number, which does not fit for the smallest one. */
static uintmax_t magnitude(intmax_t value)
{
    if (value < 0)
        return (uintmax_t)(-(value + 1)) + 1;
    return (uintmax_t)value;
}

static bool add_overflows(intmax_t a, intmax_t b)
{
    if (b > 0 && a > INTMAX_MAX - b)
        return true;
    if (b < 0 && a < INTMAX_MIN - b)
        return true;
    return false;
}

static bool sub_overflows(intmax_t a, intmax_t b)
{
    if (b < 0 && a > INTMAX_MAX + b)
        return true;
    if (b > 0 && a < INTMAX_MIN + b)
        return true;
    return false;
}

static bool mul_overflows(intmax_t a, intmax_t b)
{
    uintmax_t left = magnitude(a);
    uintmax_t right = magnitude(b);
    uintmax_t limit = (a < 0) != (b < 0) ? (uintmax_t)INTMAX_MAX + 1
                                           : (uintmax_t)INTMAX_MAX;

    if (left != 0 && right > limit / left)
        return true;
    return false;
}

static intmax_t multiply(intmax_t a, intmax_t b)
{
    uintmax_t product = magnitude(a) * magnitude(b);

    if ((a < 0) != (b < 0))
        return product == (uintmax_t)INTMAX_MAX + 1 ? INTMAX_MIN
                                                    : -(intmax_t)product;
    return (intmax_t)product;
}

/* The value of a variable is itself an expression. */
static bool evaluate_value(struct parser *p, const char *text, bool evaluate,
                           intmax_t *number)
{
    const char *saved = p->input;
    unsigned depth = p->depth;
    struct value value = {0};
    bool ok;

    if (depth >= MAX_DEPTH) {
        p->error = "expression is too deep";
        return false;
    }
    p->depth = depth + 1;
    p->input = text;
    ok = parse_expression(p, evaluate, &value);
    if (ok) {
        skip_space(p);
        if (*p->input) {
            p->error = "syntax error";
            ok = false;
        }
    }
    p->input = saved;
    p->depth = depth;
    if (!ok)
        return false;
    *number = value.number;
    return true;
}

static bool parse_number(struct parser *p, intmax_t *number)
{
    char *end;
    intmax_t value;

    errno = 0;
    value = strtoimax(p->input, &end, 0);
    if (end == p->input) {
        p->error = "expected a number";
        return false;
    }
    if (errno == ERANGE) {
        p->error = "integer overflow";
        return false;
    }
    if (name_char((unsigned char)*end, false)) {
        p->error = "not a number";
        return false;
    }
    p->input = end;
    *number = value;
    return true;
}

static bool parse_identifier(struct parser *p, bool evaluate, struct value *out)
{
    const char *start = p->input;
    size_t length = 0;
    const struct sh_var *var;
    char *name;

    while (name_char((unsigned char)p->input[length], length == 0))
        length++;
    out->name = start;
    out->length = length;
    out->number = 0;
    p->input += length;
    if (!evaluate)
        return true;
    name = strndup(start, length);
    if (!name) {
        p->error = "out of memory";
        return false;
    }
    var = sh_var_find(p->state, name);
    free(name);
    if (!var || !var->has_value || !*var->value)
        return true; /* An unset or empty variable is zero. */
    return evaluate_value(p, var->value, evaluate, &out->number);
}

/* Add one to a variable, or take one from it. */
static bool change(struct parser *p, struct value *out, bool increment,
                   bool prefix, bool evaluate)
{
    intmax_t next;
    char text[32];
    char *name;

    if (!out->name) {
        p->error = "increment needs a variable";
        return false;
    }
    if (!p->assignable) {
        p->error = "cannot assign in this context";
        return false;
    }
    if (!evaluate)
        return true;
    if (increment) {
        if (out->number == INTMAX_MAX) {
            p->error = "integer overflow";
            return false;
        }
        next = out->number + 1;
    } else {
        if (out->number == INTMAX_MIN) {
            p->error = "integer overflow";
            return false;
        }
        next = out->number - 1;
    }
    name = strndup(out->name, out->length);
    if (!name) {
        p->error = "out of memory";
        return false;
    }
    snprintf(text, sizeof text, "%" PRIdMAX, next);
    if (!sh_var_set(p->assignable, name, text, false)) {
        free(name);
        p->error = "cannot set the variable";
        return false;
    }
    free(name);
    if (prefix)
        out->number = next;
    return true;
}

static bool parse_primary(struct parser *p, bool evaluate, struct value *out)
{
    skip_space(p);
    out->name = NULL;
    out->length = 0;
    out->number = 0;
    if (*p->input == '(') {
        const char *saved = p->input;
        unsigned depth = p->depth;

        if (depth >= MAX_DEPTH) {
            p->error = "expression is too deep";
            return false;
        }
        p->depth = depth + 1;
        p->input++;
        if (!parse_expression(p, evaluate, out)) {
            p->input = saved;
            return false;
        }
        p->depth = depth;
        skip_space(p);
        if (*p->input != ')') {
            p->error = "expected a closing parenthesis";
            return false;
        }
        p->input++;
        out->name = NULL; /* A parenthesised value cannot be changed. */
        out->length = 0;
        return true;
    }
    if (digit((unsigned char)*p->input))
        return parse_number(p, &out->number);
    if (name_start((unsigned char)*p->input))
        return parse_identifier(p, evaluate, out);
    p->error = "expected a number or a variable";
    return false;
}

/* Whether a name follows, which is what makes ++ and -- an increment. */
static bool name_follows(const char *text)
{
    while (isspace((unsigned char)*text))
        text++;
    return name_start((unsigned char)*text);
}

static bool parse_unary(struct parser *p, bool evaluate, struct value *out)
{
    skip_space(p);
    if ((p->input[0] == '+' || p->input[0] == '-') && p->input[1] == p->input[0]
        && name_follows(p->input + 2)) {
        bool increment = p->input[0] == '+';

        p->input += 2;
        if (!parse_unary(p, evaluate, out))
            return false;
        return change(p, out, increment, true, evaluate);
    }
    if (p->input[0] == '+') {
        p->input++;
        return parse_unary(p, evaluate, out);
    }
    if (p->input[0] == '-') {
        p->input++;
        if (!parse_unary(p, evaluate, out))
            return false;
        if (evaluate && out->number == INTMAX_MIN) {
            p->error = "integer overflow";
            return false;
        }
        if (evaluate)
            out->number = -out->number;
        return true;
    }
    if (!parse_primary(p, evaluate, out))
        return false;
    skip_space(p);
    if (out->name && ((p->input[0] == '+' && p->input[1] == '+')
        || (p->input[0] == '-' && p->input[1] == '-'))) {
        bool increment = p->input[0] == '+';

        p->input += 2;
        return change(p, out, increment, false, evaluate);
    }
    return true;
}

static bool parse_multiplicative(struct parser *p, bool evaluate, struct value *out)
{
    struct value left;

    if (!parse_unary(p, evaluate, &left))
        return false;
    for (;;) {
        struct value right;
        intmax_t value;
        char op;

        skip_space(p);
        op = *p->input;
        if (op != '*' && op != '/' && op != '%')
            break;
        p->input++;
        if (!parse_unary(p, evaluate, &right))
            return false;
        if (!evaluate)
            continue;
        if (op == '*') {
            if (mul_overflows(left.number, right.number)) {
                p->error = "integer overflow";
                return false;
            }
            value = multiply(left.number, right.number);
        } else {
            if (right.number == 0) {
                p->error = "division by zero";
                return false;
            }
            if (left.number == INTMAX_MIN && right.number == -1) {
                p->error = "integer overflow";
                return false;
            }
            value = op == '/' ? left.number / right.number
                              : left.number % right.number;
        }
        left.number = value;
        left.name = NULL;
        left.length = 0;
    }
    *out = left;
    return true;
}

static bool parse_additive(struct parser *p, bool evaluate, struct value *out)
{
    struct value left;

    if (!parse_multiplicative(p, evaluate, &left))
        return false;
    for (;;) {
        struct value right;
        intmax_t value;
        char op;

        skip_space(p);
        op = *p->input;
        if (op != '+' && op != '-')
            break;
        p->input++;
        if (!parse_multiplicative(p, evaluate, &right))
            return false;
        if (!evaluate)
            continue;
        if (op == '+') {
            if (add_overflows(left.number, right.number)) {
                p->error = "integer overflow";
                return false;
            }
            value = left.number + right.number;
        } else {
            if (sub_overflows(left.number, right.number)) {
                p->error = "integer overflow";
                return false;
            }
            value = left.number - right.number;
        }
        left.number = value;
        left.name = NULL;
        left.length = 0;
    }
    *out = left;
    return true;
}

static bool parse_relational(struct parser *p, bool evaluate, struct value *out)
{
    struct value left;

    if (!parse_additive(p, evaluate, &left))
        return false;
    for (;;) {
        struct value right;
        intmax_t value;
        int op;

        skip_space(p);
        if (p->input[0] == '<' && p->input[1] == '=')
            op = 1;
        else if (p->input[0] == '>')
            op = p->input[1] == '=' ? 2 : 3;
        else if (p->input[0] == '<')
            op = 4;
        else
            break;
        p->input += op == 1 || op == 2 ? 2 : 1;
        if (!parse_additive(p, evaluate, &right))
            return false;
        if (!evaluate)
            continue;
        switch (op) {
        case 1: value = left.number <= right.number; break;
        case 2: value = left.number >= right.number; break;
        case 3: value = left.number > right.number; break;
        default: value = left.number < right.number; break;
        }
        left.number = value;
        left.name = NULL;
        left.length = 0;
    }
    *out = left;
    return true;
}

static bool parse_equality(struct parser *p, bool evaluate, struct value *out)
{
    struct value left;

    if (!parse_relational(p, evaluate, &left))
        return false;
    for (;;) {
        struct value right;
        intmax_t value;
        bool equal;

        skip_space(p);
        if (p->input[0] == '=' && p->input[1] == '=')
            equal = true;
        else if (p->input[0] == '!' && p->input[1] == '=')
            equal = false;
        else
            break;
        p->input += 2;
        if (!parse_relational(p, evaluate, &right))
            return false;
        if (!evaluate)
            continue;
        value = (left.number == right.number) == equal;
        left.number = value;
        left.name = NULL;
        left.length = 0;
    }
    *out = left;
    return true;
}

static bool parse_and(struct parser *p, bool evaluate, struct value *out)
{
    struct value left;

    if (!parse_equality(p, evaluate, &left))
        return false;
    for (;;) {
        struct value right;

        skip_space(p);
        if (p->input[0] != '&' || p->input[1] != '&')
            break;
        p->input += 2;
        if (!parse_equality(p, evaluate && left.number != 0, &right))
            return false;
        if (!evaluate)
            continue;
        left.number = left.number != 0 && right.number != 0;
        left.name = NULL;
        left.length = 0;
    }
    *out = left;
    return true;
}

static bool parse_or(struct parser *p, bool evaluate, struct value *out)
{
    struct value left;

    if (!parse_and(p, evaluate, &left))
        return false;
    for (;;) {
        struct value right;

        skip_space(p);
        if (p->input[0] != '|' || p->input[1] != '|')
            break;
        p->input += 2;
        if (!parse_and(p, evaluate && left.number == 0, &right))
            return false;
        if (!evaluate)
            continue;
        left.number = left.number != 0 || right.number != 0;
        left.name = NULL;
        left.length = 0;
    }
    *out = left;
    return true;
}

/* The conditional operator, which has the lowest precedence. */
static bool parse_conditional(struct parser *p, bool evaluate, struct value *out)
{
    struct value left;

    if (!parse_or(p, evaluate, &left))
        return false;
    skip_space(p);
    if (p->input[0] == '?') {
        struct value when_true;
        struct value when_false;
        bool taken = evaluate && left.number != 0;

        p->input++;
        if (!parse_conditional(p, taken, &when_true))
            return false;
        skip_space(p);
        if (p->input[0] != ':') {
            p->error = "expected a colon";
            return false;
        }
        p->input++;
        if (!parse_conditional(p, evaluate && !taken, &when_false))
            return false;
        if (evaluate)
            left = taken ? when_true : when_false;
    }
    *out = left;
    return true;
}

static bool parse_expression(struct parser *p, bool evaluate, struct value *out)
{
    return parse_conditional(p, evaluate, out);
}

bool sh_arithmetic(const struct sh_state *state, struct sh_state *assignable,
                   const char *expression, intmax_t *result, const char **error)
{
    struct parser parser = {.state = state, .assignable = assignable,
                            .input = expression};
    struct value value = {0};

    skip_space(&parser);
    if (!*parser.input) {
        *result = 0;
        return true;
    }
    if (!parse_expression(&parser, true, &value)) {
        *error = parser.error ? parser.error : "syntax error";
        return false;
    }
    skip_space(&parser);
    if (*parser.input) {
        *error = "syntax error";
        return false;
    }
    *result = value.number;
    return true;
}
