#include "arithmetic.h"
#include "options.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

/* How deep an expression may nest, and how deep the value of a variable may
   be evaluated. */
#define MAX_DEPTH 64

/* The number of bits in a value. */
#define BITS ((intmax_t)(sizeof(intmax_t) * CHAR_BIT))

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

static bool parse_expression(struct parser *p, bool evaluate,
    struct value *out);
static bool parse_assignment(struct parser *p, bool evaluate,
    struct value *out);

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

/* Take depth for a nested expression, or fail when there is too much. */
static bool enter(struct parser *p)
{
    if (p->depth >= MAX_DEPTH) {
        p->error = "expression is too deep";
        return false;
    }
    p->depth++;
    return true;
}

/* Give the depth back on every path. */
static void leave(struct parser *p, unsigned count)
{
    p->depth -= count;
}

static bool overflow(struct parser *p)
{
    p->error = "integer overflow";
    return false;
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

/* A shift to the left, which is only defined when the result still fits. */
static bool shift_left(struct parser *p, intmax_t value, intmax_t count,
    intmax_t *result)
{
    uintmax_t size = magnitude(value);
    uintmax_t limit = value < 0 ? (uintmax_t)INTMAX_MAX + 1
                                : (uintmax_t)INTMAX_MAX;

    if (size > (limit >> count))
        return overflow(p);
    size <<= count;
    if (value < 0)
        *result = size == (uintmax_t)INTMAX_MAX + 1 ? INTMAX_MIN
                                                    : -(intmax_t)size;
    else
        *result = (intmax_t)size;
    return true;
}

/* A shift to the right, which keeps the sign of the value. */
static bool shift_right(intmax_t value, intmax_t count, intmax_t *result)
{
    uintmax_t size = magnitude(value);
    uintmax_t divisor = (uintmax_t)1 << count;

    if (value < 0)
        *result = -(intmax_t)((size + divisor - 1) / divisor);
    else
        *result = (intmax_t)(size / divisor);
    return true;
}

/* Apply a binary operator to two values. */
static bool apply(struct parser *p, char op, intmax_t left, intmax_t right,
    intmax_t *result)
{
    switch (op) {
    case '+':
        if (add_overflows(left, right))
            return overflow(p);
        *result = left + right;
        return true;
    case '-':
        if (sub_overflows(left, right))
            return overflow(p);
        *result = left - right;
        return true;
    case '*':
        if (mul_overflows(left, right))
            return overflow(p);
        *result = multiply(left, right);
        return true;
    case '/':
        if (right == 0) {
            p->error = "division by zero";
            return false;
        }
        if (left == INTMAX_MIN && right == -1)
            return overflow(p);
        *result = left / right;
        return true;
    case '%':
        if (right == 0) {
            p->error = "division by zero";
            return false;
        }
        if (left == INTMAX_MIN && right == -1)
            return overflow(p);
        *result = left % right;
        return true;
    case '&':
        *result = left & right;
        return true;
    case '|':
        *result = left | right;
        return true;
    case '^':
        *result = left ^ right;
        return true;
    case 'L':
        if (right < 0 || right >= BITS) {
            p->error = "invalid shift count";
            return false;
        }
        return shift_left(p, left, right, result);
    case 'R':
        if (right < 0 || right >= BITS) {
            p->error = "invalid shift count";
            return false;
        }
        return shift_right(left, right, result);
    }
    p->error = "unknown operator";
    return false;
}

/* The value of a variable is itself an expression. */
static bool evaluate_value(struct parser *p, const char *text, bool evaluate,
                           intmax_t *number)
{
    const char *saved = p->input;
    struct value value = {0};
    bool ok;

    if (!enter(p))
        return false;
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
    leave(p, 1);
    if (!ok)
        return false;
    *number = value.number;
    return true;
}

/* The value of a variable, which is zero when it is unset or empty. */
static bool variable_value(struct parser *p, const char *name, size_t length,
    bool evaluate, intmax_t *number)
{
    const struct sh_var *var;
    char *copy = strndup(name, length);

    if (!copy) {
        p->error = "out of memory";
        return false;
    }
    var = sh_var_find(p->state, copy);
    if (!var && strcmp(copy, "LINENO") == 0) {
        free(copy);
        *number = (intmax_t)sh_line_number(p->state);
        return true;
    }
    free(copy);
    if (evaluate && !(var && var->has_value) && sh_option_on(p->state, SH_NOUNSET)) {
        p->error = "variable not set";
        return false;
    }
    if (!var || !var->has_value || !*var->value) {
        *number = 0;
        return true;
    }
    return evaluate_value(p, var->value, evaluate, number);
}

/* Set a variable to a number. */
static bool set_number(struct parser *p, const char *name, size_t length,
    intmax_t number)
{
    char text[32];
    char *copy = strndup(name, length);

    if (!copy) {
        p->error = "out of memory";
        return false;
    }
    snprintf(text, sizeof text, "%" PRIdMAX, number);
    if (!sh_var_writable(p->state, copy) || !sh_var_set(p->assignable, copy, text, false)) {
        free(copy);
        p->error = "cannot set the variable";
        return false;
    }
    free(copy);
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

    while (name_char((unsigned char)p->input[length], length == 0))
        length++;
    out->name = start;
    out->length = length;
    out->number = 0;
    p->input += length;
    if (!evaluate)
        return true;
    return variable_value(p, start, length, evaluate, &out->number);
}

/* Add one to a variable, or take one from it. */
static bool change(struct parser *p, struct value *out, bool increment,
                   bool prefix, bool evaluate)
{
    intmax_t next;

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
        if (out->number == INTMAX_MAX)
            return overflow(p);
        next = out->number + 1;
    } else {
        if (out->number == INTMAX_MIN)
            return overflow(p);
        next = out->number - 1;
    }
    if (!set_number(p, out->name, out->length, next))
        return false;
    if (prefix)
        out->number = next;
    out->name = NULL; /* The result is a value, not a variable. */
    out->length = 0;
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

        if (!enter(p))
            return false;
        p->input++;
        if (!parse_expression(p, evaluate, out)) {
            p->input = saved;
            leave(p, 1);
            return false;
        }
        leave(p, 1);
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
    struct value value = {0};
    char op;
    bool ok;

    skip_space(p);
    /* A prefix ++ or -- needs a variable after it. */
    if ((p->input[0] == '+' || p->input[0] == '-') && p->input[1] == p->input[0]
        && name_follows(p->input + 2)) {
        bool increment = p->input[0] == '+';

        if (!enter(p))
            return false;
        p->input += 2;
        ok = parse_unary(p, evaluate, &value);
        leave(p, 1);
        if (!ok)
            return false;
        if (!change(p, &value, increment, true, evaluate))
            return false;
        *out = value;
        return true;
    }
    /* A negation, a complement or a sign in front of a value. The "!=" of a
       comparison is not a negation. */
    op = *p->input;
    if (op == '!' && p->input[1] == '=')
        op = '\0';
    if (op == '+' || op == '-' || op == '!' || op == '~') {
        if (!enter(p))
            return false;
        p->input++;
        ok = parse_unary(p, evaluate, &value);
        leave(p, 1);
        if (!ok)
            return false;
        if (evaluate) {
            if (op == '!')
                value.number = value.number == 0;
            else if (op == '~')
                value.number = ~value.number;
            else if (op == '-') {
                if (value.number == INTMAX_MIN)
                    return overflow(p);
                value.number = -value.number;
            }
        }
        value.name = NULL;
        value.length = 0;
        *out = value;
        return true;
    }
    /* The operand, with a possible postfix ++ or --. */
    if (!parse_primary(p, evaluate, &value))
        return false;
    skip_space(p);
    if (value.name && ((p->input[0] == '+' && p->input[1] == '+')
        || (p->input[0] == '-' && p->input[1] == '-'))) {
        bool increment = p->input[0] == '+';

        p->input += 2;
        if (!change(p, &value, increment, false, evaluate))
            return false;
    }
    *out = value;
    return true;
}

static bool parse_multiplicative(struct parser *p, bool evaluate,
    struct value *out)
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
        if (!apply(p, op, left.number, right.number, &value))
            return false;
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
        if (!apply(p, op, left.number, right.number, &value))
            return false;
        left.number = value;
        left.name = NULL;
        left.length = 0;
    }
    *out = left;
    return true;
}

static bool parse_shift(struct parser *p, bool evaluate, struct value *out)
{
    struct value left;

    if (!parse_additive(p, evaluate, &left))
        return false;
    for (;;) {
        struct value right;
        intmax_t value;
        char op;

        skip_space(p);
        if (p->input[0] == '<' && p->input[1] == '<')
            op = 'L';
        else if (p->input[0] == '>' && p->input[1] == '>')
            op = 'R';
        else
            break;
        p->input += 2;
        if (!parse_additive(p, evaluate, &right))
            return false;
        if (!evaluate)
            continue;
        if (!apply(p, op, left.number, right.number, &value))
            return false;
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

    if (!parse_shift(p, evaluate, &left))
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
        if (!parse_shift(p, evaluate, &right))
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

/* The bitwise and, which is not the "&&" of a logic. */
static bool parse_bitwise_and(struct parser *p, bool evaluate,
    struct value *out)
{
    struct value left;

    if (!parse_equality(p, evaluate, &left))
        return false;
    for (;;) {
        struct value right;
        intmax_t value;

        skip_space(p);
        if (p->input[0] != '&' || p->input[1] == '&')
            break;
        p->input++;
        if (!parse_equality(p, evaluate, &right))
            return false;
        if (!evaluate)
            continue;
        if (!apply(p, '&', left.number, right.number, &value))
            return false;
        left.number = value;
        left.name = NULL;
        left.length = 0;
    }
    *out = left;
    return true;
}

/* The bitwise exclusive or. */
static bool parse_bitwise_xor(struct parser *p, bool evaluate,
    struct value *out)
{
    struct value left;

    if (!parse_bitwise_and(p, evaluate, &left))
        return false;
    for (;;) {
        struct value right;
        intmax_t value;

        skip_space(p);
        if (p->input[0] != '^')
            break;
        p->input++;
        if (!parse_bitwise_and(p, evaluate, &right))
            return false;
        if (!evaluate)
            continue;
        if (!apply(p, '^', left.number, right.number, &value))
            return false;
        left.number = value;
        left.name = NULL;
        left.length = 0;
    }
    *out = left;
    return true;
}

/* The bitwise or, which is not the "||" of a logic. */
static bool parse_bitwise_or(struct parser *p, bool evaluate, struct value *out)
{
    struct value left;

    if (!parse_bitwise_xor(p, evaluate, &left))
        return false;
    for (;;) {
        struct value right;
        intmax_t value;

        skip_space(p);
        if (p->input[0] != '|' || p->input[1] == '|')
            break;
        p->input++;
        if (!parse_bitwise_xor(p, evaluate, &right))
            return false;
        if (!evaluate)
            continue;
        if (!apply(p, '|', left.number, right.number, &value))
            return false;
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

    if (!parse_bitwise_or(p, evaluate, &left))
        return false;
    for (;;) {
        struct value right;

        skip_space(p);
        if (p->input[0] != '&' || p->input[1] != '&')
            break;
        p->input += 2;
        if (!parse_bitwise_or(p, evaluate && left.number != 0, &right))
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

/*
 * The conditional operator, which has a lower precedence than the logic.
 * Between the "?" and the ":" there is a whole expression, and after the ":"
 * there is a conditional expression, as in C.
 */
static bool parse_conditional(struct parser *p, bool evaluate,
    struct value *out)
{
    struct value left;

    if (!parse_or(p, evaluate, &left))
        return false;
    skip_space(p);
    if (p->input[0] == '?') {
        struct value when_true;
        struct value when_false;
        bool taken = evaluate && left.number != 0;

        if (!enter(p))
            return false;
        p->input++;
        if (!parse_assignment(p, taken, &when_true)) {
            leave(p, 1);
            return false;
        }
        skip_space(p);
        if (p->input[0] != ':') {
            leave(p, 1);
            p->error = "expected a colon";
            return false;
        }
        p->input++;
        if (!parse_conditional(p, evaluate && !taken, &when_false)) {
            leave(p, 1);
            return false;
        }
        leave(p, 1);
        if (evaluate)
            left = taken ? when_true : when_false;
    }
    *out = left;
    return true;
}

/* The assignment operator at text, or null when there is none. */
static const char *assignment_operator(const char *text)
{
    static const char *const operators[] = {"+=", "-=", "*=", "/=", "%=",
        "<<=", ">>=", "&=", "^=", "|=", "="};
    size_t count = sizeof operators / sizeof operators[0];

    for (size_t i = 0; i < count; i++) {
        size_t length = strlen(operators[i]);

        if (strncmp(text, operators[i], length) != 0)
            continue;
        /* A plain "=" is not the "==" of a comparison. */
        if (length == 1 && text[1] == '=')
            return NULL;
        return operators[i];
    }
    return NULL;
}

/* The operator of a compound assignment. */
static char compound_operator(const char *op)
{
    switch (op[0]) {
    case '+': return '+';
    case '-': return '-';
    case '*': return '*';
    case '/': return '/';
    case '%': return '%';
    case '&': return '&';
    case '^': return '^';
    case '|': return '|';
    case '<': return 'L';
    default: return 'R';
    }
}

static bool parse_assignment(struct parser *p, bool evaluate, struct value *out)
{
    struct value left;
    bool ok;

    skip_space(p);
    /* An assignment starts with the name of a variable. */
    if (name_start((unsigned char)p->input[0])) {
        const char *start = p->input;
        size_t length = 0;
        const char *after;
        const char *op;

        while (name_char((unsigned char)p->input[length], length == 0))
            length++;
        after = start + length;
        while (isspace((unsigned char)*after))
            after++;
        op = assignment_operator(after);
        if (op) {
            struct value right;
            intmax_t current = 0;
            intmax_t value;

            if (!p->assignable) {
                p->error = "cannot assign in this context";
                return false;
            }
            if (!enter(p))
                return false;
            p->input = after + strlen(op);
            ok = parse_assignment(p, evaluate, &right);
            leave(p, 1);
            if (!ok)
                return false;
            value = right.number;
            if (evaluate) {
                if (op[1] != '\0') {
                    if (!variable_value(p, start, length, evaluate, &current))
                        return false;
                    if (!apply(p, compound_operator(op), current, right.number,
                            &value))
                        return false;
                }
                if (!set_number(p, start, length, value))
                    return false;
            }
            out->number = value;
            out->name = NULL;
            out->length = 0;
            return true;
        }
    }
    /* Not an assignment, but an expression. */
    if (!parse_conditional(p, evaluate, &left))
        return false;
    skip_space(p);
    if (assignment_operator(p->input)) {
        p->error = "assignment needs a variable";
        return false;
    }
    *out = left;
    return true;
}

static bool parse_expression(struct parser *p, bool evaluate,
    struct value *out)
{
    return parse_assignment(p, evaluate, out);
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
