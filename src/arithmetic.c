#include "arithmetic.h"
#include "options.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define MAX_DEPTH 64

#define BITS ((intmax_t)(sizeof(intmax_t) * CHAR_BIT))

struct value {
    intmax_t number;
    const char *name;
    size_t length;
};

struct parser {
    const struct sh_state *state;
    struct sh_state *assignable;
    const char *input;
    const char *error;
    unsigned depth;
};

static bool parse_expression(struct parser *parser, bool evaluate,
    struct value *out);
static bool parse_assignment(struct parser *parser, bool evaluate,
    struct value *out);

static void skip_space(struct parser *parser)
{
    while (isspace((unsigned char)*parser->input))
        parser->input++;
}

static bool is_letter(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static bool is_digit(unsigned char c)
{
    return c >= '0' && c <= '9';
}

static bool name_start(unsigned char c)
{
    return is_letter(c) || c == '_';
}

static bool is_name_character(unsigned char c, bool first)
{
    return is_letter(c) || c == '_' || (!first && is_digit(c));
}

static bool enter_nested_expression(struct parser *parser)
{
    if (parser->depth >= MAX_DEPTH) {
        parser->error = "expression is too deep";
        return false;
    }
    parser->depth++;
    return true;
}

static void leave_nested_expressions(struct parser *parser, unsigned count)
{
    parser->depth -= count;
}

static bool report_overflow(struct parser *parser)
{
    parser->error = "integer overflow";
    return false;
}

static uintmax_t absolute_value(intmax_t value)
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

static uintmax_t largest_absolute_value(bool negative)
{
    if (negative)
        return (uintmax_t)INTMAX_MAX + 1;
    return (uintmax_t)INTMAX_MAX;
}

static intmax_t with_sign(uintmax_t absolute, bool negative)
{
    if (!negative)
        return (intmax_t)absolute;
    if (absolute > (uintmax_t)INTMAX_MAX)
        return INTMAX_MIN;
    return -(intmax_t)absolute;
}

static bool mul_overflows(intmax_t a, intmax_t b)
{
    uintmax_t left = absolute_value(a);
    uintmax_t right = absolute_value(b);
    uintmax_t limit = largest_absolute_value((a < 0) != (b < 0));

    return left != 0 && right > limit / left;
}

static intmax_t multiply(intmax_t a, intmax_t b)
{
    return with_sign(absolute_value(a) * absolute_value(b), (a < 0) != (b < 0));
}

static bool shift_left(struct parser *parser, intmax_t value, intmax_t count,
    intmax_t *result)
{
    uintmax_t size = absolute_value(value);

    if (size > (largest_absolute_value(value < 0) >> count))
        return report_overflow(parser);
    *result = with_sign(size << count, value < 0);
    return true;
}

static bool shift_right(intmax_t value, intmax_t count, intmax_t *result)
{
    uintmax_t size = absolute_value(value);
    uintmax_t divisor = (uintmax_t)1 << count;

    if (value < 0)
        *result = -(intmax_t)((size + divisor - 1) / divisor);
    else
        *result = (intmax_t)(size / divisor);
    return true;
}

static bool apply_operator(struct parser *parser, char op, intmax_t left, intmax_t right,
    intmax_t *result)
{
    switch (op) {
    case '+':
        if (add_overflows(left, right))
            return report_overflow(parser);
        *result = left + right;
        return true;
    case '-':
        if (sub_overflows(left, right))
            return report_overflow(parser);
        *result = left - right;
        return true;
    case '*':
        if (mul_overflows(left, right))
            return report_overflow(parser);
        *result = multiply(left, right);
        return true;
    case '/':
        if (right == 0) {
            parser->error = "division by zero";
            return false;
        }
        if (left == INTMAX_MIN && right == -1)
            return report_overflow(parser);
        *result = left / right;
        return true;
    case '%':
        if (right == 0) {
            parser->error = "division by zero";
            return false;
        }
        if (left == INTMAX_MIN && right == -1)
            return report_overflow(parser);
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
            parser->error = "invalid shift count";
            return false;
        }
        return shift_left(parser, left, right, result);
    case 'R':
        if (right < 0 || right >= BITS) {
            parser->error = "invalid shift count";
            return false;
        }
        return shift_right(left, right, result);
    }
    parser->error = "unknown operator";
    return false;
}

static bool evaluate_variable_text(struct parser *parser, const char *text, bool evaluate,
                                   intmax_t *number)
{
    const char *saved = parser->input;
    struct value value = {0};
    bool ok;

    if (!enter_nested_expression(parser))
        return false;
    parser->input = text;
    ok = parse_expression(parser, evaluate, &value);
    if (ok) {
        skip_space(parser);
        if (*parser->input) {
            parser->error = "syntax error";
            ok = false;
        }
    }
    parser->input = saved;
    leave_nested_expressions(parser, 1);
    if (!ok)
        return false;
    *number = value.number;
    return true;
}

static bool variable_value(struct parser *parser, const char *name, size_t length,
    bool evaluate, intmax_t *number)
{
    const struct sh_var *var;
    char *copy = strndup(name, length);

    if (!copy) {
        parser->error = "out of memory";
        return false;
    }
    var = sh_var_find(parser->state, copy);
    if (!var && strcmp(copy, "LINENO") == 0) {
        free(copy);
        *number = (intmax_t)sh_line_number(parser->state);
        return true;
    }
    free(copy);
    if (evaluate && !(var && var->has_value) && sh_option_on(parser->state, SH_NOUNSET)) {
        parser->error = "variable not set";
        return false;
    }
    if (!var || !var->has_value || !*var->value) {
        *number = 0;
        return true;
    }
    return evaluate_variable_text(parser, var->value, evaluate, number);
}

static bool set_variable_to_number(struct parser *parser, const char *name, size_t length,
    intmax_t number)
{
    char text[32];
    char *copy = strndup(name, length);

    if (!copy) {
        parser->error = "out of memory";
        return false;
    }
    snprintf(text, sizeof text, "%" PRIdMAX, number);
    if (!sh_var_is_writable(parser->state, copy)
        || !sh_var_set(parser->assignable, copy, text, false)) {
        free(copy);
        parser->error = "cannot set the variable";
        return false;
    }
    free(copy);
    return true;
}

static bool parse_number(struct parser *parser, intmax_t *number)
{
    char *end;
    intmax_t value;

    errno = 0;
    value = strtoimax(parser->input, &end, 0);
    if (end == parser->input) {
        parser->error = "expected a number";
        return false;
    }
    if (errno == ERANGE) {
        parser->error = "integer overflow";
        return false;
    }
    if (is_name_character((unsigned char)*end, false)) {
        parser->error = "not a number";
        return false;
    }
    parser->input = end;
    *number = value;
    return true;
}

static bool parse_identifier(struct parser *parser, bool evaluate, struct value *out)
{
    const char *start = parser->input;
    size_t length = 0;

    while (is_name_character((unsigned char)parser->input[length], length == 0))
        length++;
    out->name = start;
    out->length = length;
    out->number = 0;
    parser->input += length;
    if (!evaluate)
        return true;
    return variable_value(parser, start, length, evaluate, &out->number);
}

static bool increment_or_decrement(struct parser *parser, struct value *out, bool increment,
                                   bool prefix, bool evaluate)
{
    intmax_t next;

    if (!out->name) {
        parser->error = "increment needs a variable";
        return false;
    }
    if (!parser->assignable) {
        parser->error = "cannot assign in this context";
        return false;
    }
    if (!evaluate)
        return true;
    if (increment) {
        if (out->number == INTMAX_MAX)
            return report_overflow(parser);
        next = out->number + 1;
    } else {
        if (out->number == INTMAX_MIN)
            return report_overflow(parser);
        next = out->number - 1;
    }
    if (!set_variable_to_number(parser, out->name, out->length, next))
        return false;
    if (prefix)
        out->number = next;
    out->name = NULL;
    out->length = 0;
    return true;
}

static bool parse_primary(struct parser *parser, bool evaluate, struct value *out)
{
    skip_space(parser);
    out->name = NULL;
    out->length = 0;
    out->number = 0;
    if (*parser->input == '(') {
        const char *saved = parser->input;

        if (!enter_nested_expression(parser))
            return false;
        parser->input++;
        if (!parse_expression(parser, evaluate, out)) {
            parser->input = saved;
            leave_nested_expressions(parser, 1);
            return false;
        }
        leave_nested_expressions(parser, 1);
        skip_space(parser);
        if (*parser->input != ')') {
            parser->error = "expected a closing parenthesis";
            return false;
        }
        parser->input++;
        out->name = NULL;
        out->length = 0;
        return true;
    }
    if (is_digit((unsigned char)*parser->input))
        return parse_number(parser, &out->number);
    if (name_start((unsigned char)*parser->input))
        return parse_identifier(parser, evaluate, out);
    parser->error = "expected a number or a variable";
    return false;
}

static bool is_followed_by_name(const char *text)
{
    while (isspace((unsigned char)*text))
        text++;
    return name_start((unsigned char)*text);
}

static bool parse_unary(struct parser *parser, bool evaluate, struct value *out);

static bool parse_prefix_increment(struct parser *parser, bool evaluate, struct value *out)
{
    bool increment = parser->input[0] == '+';
    bool ok;

    if (!enter_nested_expression(parser))
        return false;
    parser->input += 2;
    ok = parse_unary(parser, evaluate, out);
    leave_nested_expressions(parser, 1);
    return ok && increment_or_decrement(parser, out, increment, true, evaluate);
}

static bool parse_sign_or_not(struct parser *parser, bool evaluate, struct value *out)
{
    char op = *parser->input;
    bool ok;

    if (!enter_nested_expression(parser))
        return false;
    parser->input++;
    ok = parse_unary(parser, evaluate, out);
    leave_nested_expressions(parser, 1);
    if (!ok)
        return false;
    out->name = NULL;
    out->length = 0;
    if (!evaluate)
        return true;
    if (op == '-' && out->number == INTMAX_MIN)
        return report_overflow(parser);
    if (op == '-')
        out->number = -out->number;
    else if (op == '~')
        out->number = ~out->number;
    else if (op == '!')
        out->number = out->number == 0;
    return true;
}

static bool is_doubled_sign(const char *text)
{
    return (text[0] == '+' || text[0] == '-') && text[1] == text[0];
}

static bool parse_unary(struct parser *parser, bool evaluate, struct value *out)
{
    bool increment;

    skip_space(parser);
    if (is_doubled_sign(parser->input) && is_followed_by_name(parser->input + 2))
        return parse_prefix_increment(parser, evaluate, out);
    if (*parser->input && strchr("+-~", *parser->input))
        return parse_sign_or_not(parser, evaluate, out);
    if (parser->input[0] == '!' && parser->input[1] != '=')
        return parse_sign_or_not(parser, evaluate, out);
    if (!parse_primary(parser, evaluate, out))
        return false;
    skip_space(parser);
    if (!out->name || !is_doubled_sign(parser->input))
        return true;
    increment = parser->input[0] == '+';
    parser->input += 2;
    return increment_or_decrement(parser, out, increment, false, evaluate);
}

static bool parse_multiplicative(struct parser *parser, bool evaluate,
    struct value *out)
{
    struct value left;

    if (!parse_unary(parser, evaluate, &left))
        return false;
    for (;;) {
        struct value right;
        intmax_t value;
        char op;

        skip_space(parser);
        op = *parser->input;
        if (op != '*' && op != '/' && op != '%')
            break;
        parser->input++;
        if (!parse_unary(parser, evaluate, &right))
            return false;
        if (!evaluate)
            continue;
        if (!apply_operator(parser, op, left.number, right.number, &value))
            return false;
        left.number = value;
        left.name = NULL;
        left.length = 0;
    }
    *out = left;
    return true;
}

static bool parse_additive(struct parser *parser, bool evaluate, struct value *out)
{
    struct value left;

    if (!parse_multiplicative(parser, evaluate, &left))
        return false;
    for (;;) {
        struct value right;
        intmax_t value;
        char op;

        skip_space(parser);
        op = *parser->input;
        if (op != '+' && op != '-')
            break;
        parser->input++;
        if (!parse_multiplicative(parser, evaluate, &right))
            return false;
        if (!evaluate)
            continue;
        if (!apply_operator(parser, op, left.number, right.number, &value))
            return false;
        left.number = value;
        left.name = NULL;
        left.length = 0;
    }
    *out = left;
    return true;
}

static bool parse_shift(struct parser *parser, bool evaluate, struct value *out)
{
    struct value left;

    if (!parse_additive(parser, evaluate, &left))
        return false;
    for (;;) {
        struct value right;
        intmax_t value;
        char op;

        skip_space(parser);
        if (parser->input[0] == '<' && parser->input[1] == '<')
            op = 'L';
        else if (parser->input[0] == '>' && parser->input[1] == '>')
            op = 'R';
        else
            break;
        parser->input += 2;
        if (!parse_additive(parser, evaluate, &right))
            return false;
        if (!evaluate)
            continue;
        if (!apply_operator(parser, op, left.number, right.number, &value))
            return false;
        left.number = value;
        left.name = NULL;
        left.length = 0;
    }
    *out = left;
    return true;
}

static bool parse_relational(struct parser *parser, bool evaluate, struct value *out)
{
    struct value left;

    if (!parse_shift(parser, evaluate, &left))
        return false;
    for (;;) {
        struct value right;
        char op;
        bool or_equal;

        skip_space(parser);
        op = parser->input[0];
        if (op != '<' && op != '>')
            break;
        or_equal = parser->input[1] == '=';
        parser->input += 1 + or_equal;
        if (!parse_shift(parser, evaluate, &right))
            return false;
        if (!evaluate)
            continue;
        if (or_equal && left.number == right.number)
            left.number = true;
        else if (op == '<')
            left.number = left.number < right.number;
        else
            left.number = left.number > right.number;
        left.name = NULL;
        left.length = 0;
    }
    *out = left;
    return true;
}

static bool parse_equality(struct parser *parser, bool evaluate, struct value *out)
{
    struct value left;

    if (!parse_relational(parser, evaluate, &left))
        return false;
    for (;;) {
        struct value right;
        intmax_t value;
        bool equal;

        skip_space(parser);
        if (parser->input[0] == '=' && parser->input[1] == '=')
            equal = true;
        else if (parser->input[0] == '!' && parser->input[1] == '=')
            equal = false;
        else
            break;
        parser->input += 2;
        if (!parse_relational(parser, evaluate, &right))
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

static bool parse_bitwise_and(struct parser *parser, bool evaluate,
    struct value *out)
{
    struct value left;

    if (!parse_equality(parser, evaluate, &left))
        return false;
    for (;;) {
        struct value right;
        intmax_t value;

        skip_space(parser);
        if (parser->input[0] != '&' || parser->input[1] == '&')
            break;
        parser->input++;
        if (!parse_equality(parser, evaluate, &right))
            return false;
        if (!evaluate)
            continue;
        if (!apply_operator(parser, '&', left.number, right.number, &value))
            return false;
        left.number = value;
        left.name = NULL;
        left.length = 0;
    }
    *out = left;
    return true;
}

static bool parse_bitwise_xor(struct parser *parser, bool evaluate,
    struct value *out)
{
    struct value left;

    if (!parse_bitwise_and(parser, evaluate, &left))
        return false;
    for (;;) {
        struct value right;
        intmax_t value;

        skip_space(parser);
        if (parser->input[0] != '^')
            break;
        parser->input++;
        if (!parse_bitwise_and(parser, evaluate, &right))
            return false;
        if (!evaluate)
            continue;
        if (!apply_operator(parser, '^', left.number, right.number, &value))
            return false;
        left.number = value;
        left.name = NULL;
        left.length = 0;
    }
    *out = left;
    return true;
}

static bool parse_bitwise_or(struct parser *parser, bool evaluate, struct value *out)
{
    struct value left;

    if (!parse_bitwise_xor(parser, evaluate, &left))
        return false;
    for (;;) {
        struct value right;
        intmax_t value;

        skip_space(parser);
        if (parser->input[0] != '|' || parser->input[1] == '|')
            break;
        parser->input++;
        if (!parse_bitwise_xor(parser, evaluate, &right))
            return false;
        if (!evaluate)
            continue;
        if (!apply_operator(parser, '|', left.number, right.number, &value))
            return false;
        left.number = value;
        left.name = NULL;
        left.length = 0;
    }
    *out = left;
    return true;
}

static bool parse_logical_and(struct parser *parser, bool evaluate, struct value *out)
{
    struct value left;

    if (!parse_bitwise_or(parser, evaluate, &left))
        return false;
    for (;;) {
        struct value right;

        skip_space(parser);
        if (parser->input[0] != '&' || parser->input[1] != '&')
            break;
        parser->input += 2;
        if (!parse_bitwise_or(parser, evaluate && left.number != 0, &right))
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

static bool parse_logical_or(struct parser *parser, bool evaluate, struct value *out)
{
    struct value left;

    if (!parse_logical_and(parser, evaluate, &left))
        return false;
    for (;;) {
        struct value right;

        skip_space(parser);
        if (parser->input[0] != '|' || parser->input[1] != '|')
            break;
        parser->input += 2;
        if (!parse_logical_and(parser, evaluate && left.number == 0, &right))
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

static bool parse_conditional(struct parser *parser, bool evaluate,
    struct value *out)
{
    struct value left;

    if (!parse_logical_or(parser, evaluate, &left))
        return false;
    skip_space(parser);
    if (parser->input[0] == '?') {
        struct value when_true;
        struct value when_false;
        bool taken = evaluate && left.number != 0;

        if (!enter_nested_expression(parser))
            return false;
        parser->input++;
        if (!parse_assignment(parser, taken, &when_true)) {
            leave_nested_expressions(parser, 1);
            return false;
        }
        skip_space(parser);
        if (parser->input[0] != ':') {
            leave_nested_expressions(parser, 1);
            parser->error = "expected a colon";
            return false;
        }
        parser->input++;
        if (!parse_conditional(parser, evaluate && !taken, &when_false)) {
            leave_nested_expressions(parser, 1);
            return false;
        }
        leave_nested_expressions(parser, 1);
        if (taken)
            left = when_true;
        else if (evaluate)
            left = when_false;
    }
    *out = left;
    return true;
}

static const char *find_assignment_operator(const char *text)
{
    static const char *const operators[] = {"+=", "-=", "*=", "/=", "%=",
        "<<=", ">>=", "&=", "^=", "|=", "="};
    size_t count = sizeof operators / sizeof operators[0];

    for (size_t i = 0; i < count; i++) {
        size_t length = strlen(operators[i]);

        if (strncmp(text, operators[i], length) != 0)
            continue;
        if (length == 1 && text[1] == '=')
            return NULL;
        return operators[i];
    }
    return NULL;
}

static char operator_of_compound_assignment(const char *op)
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

static bool parse_assigned_value(struct parser *parser, bool evaluate, struct value *out)
{
    bool ok;

    if (!parser->assignable) {
        parser->error = "cannot assign in this context";
        return false;
    }
    if (!enter_nested_expression(parser))
        return false;
    ok = parse_assignment(parser, evaluate, out);
    leave_nested_expressions(parser, 1);
    out->name = NULL;
    out->length = 0;
    return ok;
}

static bool assign_to_variable(struct parser *parser, const char *name, size_t length,
    const char *op, struct value *value)
{
    intmax_t current = 0;

    if (op[1] != '\0') {
        if (!variable_value(parser, name, length, true, &current))
            return false;
        if (!apply_operator(parser, operator_of_compound_assignment(op), current, value->number,
                &value->number))
            return false;
    }
    return set_variable_to_number(parser, name, length, value->number);
}

static bool parse_assignment(struct parser *parser, bool evaluate, struct value *out)
{
    const char *name;
    const char *after;
    const char *op = NULL;
    size_t length = 0;

    skip_space(parser);
    name = parser->input;
    while (is_name_character((unsigned char)name[length], length == 0))
        length++;
    after = name + length;
    while (isspace((unsigned char)*after))
        after++;
    if (length > 0)
        op = find_assignment_operator(after);
    if (op) {
        parser->input = after + strlen(op);
        if (!parse_assigned_value(parser, evaluate, out))
            return false;
        return !evaluate || assign_to_variable(parser, name, length, op, out);
    }
    if (!parse_conditional(parser, evaluate, out))
        return false;
    skip_space(parser);
    if (find_assignment_operator(parser->input)) {
        parser->error = "assignment needs a variable";
        return false;
    }
    return true;
}

static bool parse_expression(struct parser *parser, bool evaluate,
    struct value *out)
{
    return parse_assignment(parser, evaluate, out);
}

bool sh_evaluate_arithmetic(const struct sh_state *state, struct sh_state *assignable,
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
