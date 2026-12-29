#include "arithmetic.h"

#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

enum operation {
    A_NONE, A_OR, A_AND, A_EQUAL, A_NOT_EQUAL, A_LE, A_GE, A_LT, A_GT,
    A_ADD, A_SUB, A_MUL, A_DIV, A_MOD, A_INC, A_DEC
};

struct operator {
    const char *text;
    enum operation kind;
    int precedence;
};

struct parser {
    struct sh_state *state;
    const char *input;
    const char *error;
    unsigned depth;
};

struct value {
    intmax_t number;
    const char *name;
    size_t length;
};

static const struct operator operators[] = {
    {"||", A_OR, 1}, {"&&", A_AND, 2}, {"==", A_EQUAL, 3}, {"!=", A_NOT_EQUAL, 3},
    {"<=", A_LE, 4}, {">=", A_GE, 4}, {"<", A_LT, 4}, {">", A_GT, 4},
    {"++", A_INC, 0}, {"--", A_DEC, 0}, {"+", A_ADD, 5}, {"-", A_SUB, 5},
    {"*", A_MUL, 6}, {"/", A_DIV, 6}, {"%", A_MOD, 6}
};

static void skip_space(struct parser *p)
{
    while (isspace((unsigned char)*p->input))
        p->input++;
}

static const struct operator *peek(struct parser *p)
{
    skip_space(p);
    for (size_t i = 0; i < sizeof(operators) / sizeof(operators[0]); i++) {
        if (strncmp(p->input, operators[i].text, strlen(operators[i].text)) == 0)
            return &operators[i];
    }
    return NULL;
}

static bool digit_name(unsigned char c, bool first)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_'
        || (!first && c >= '0' && c <= '9');
}

static intmax_t read_number(struct parser *p, const char *text, const char **end)
{
    char *after;
    intmax_t number;

    errno = 0;
    number = strtoimax(text, &after, 0);
    *end = after;
    if (errno == ERANGE)
        p->error = "integer overflow";
    else if (after == text)
        p->error = "expected integer";
    return number;
}

static intmax_t read_variable(struct parser *p, struct value value)
{
    char *name = strndup(value.name, value.length);
    const struct sh_var *var;
    const char *end;
    intmax_t result = 0;

    if (!name) {
        p->error = "out of memory";
        return 0;
    }
    var = sh_var_find(p->state, name);
    if (var && var->has_value && var->value[0]) {
        result = read_number(p, var->value, &end);
        while (isspace((unsigned char)*end))
            end++;
        if (*end && !p->error)
            p->error = "variable is not an integer";
    }
    free(name);
    return result;
}

static intmax_t checked(struct parser *p, enum operation op, intmax_t left, intmax_t right)
{
    intmax_t result = 0;
    bool overflow = false;

    switch (op) {
    case A_ADD: overflow = __builtin_add_overflow(left, right, &result); break;
    case A_SUB: overflow = __builtin_sub_overflow(left, right, &result); break;
    case A_MUL: overflow = __builtin_mul_overflow(left, right, &result); break;
    case A_DIV:
    case A_MOD:
        if (right == 0)
            p->error = "division by zero";
        else if (left == INTMAX_MIN && right == -1)
            overflow = true;
        else if (op == A_DIV)
            result = left / right;
        else
            result = left % right;
        break;
    case A_LE: result = left <= right; break;
    case A_GE: result = left >= right; break;
    case A_LT: result = left < right; break;
    case A_GT: result = left > right; break;
    case A_EQUAL: result = left == right; break;
    case A_NOT_EQUAL: result = left != right; break;
    case A_OR: result = left || right; break;
    case A_AND: result = left && right; break;
    default: p->error = "invalid operator"; break;
    }
    if (overflow)
        p->error = "integer overflow";
    return result;
}

static struct value change(struct parser *p, struct value value, bool increment,
                           bool prefix, bool evaluate)
{
    struct value result = {.number = value.number};
    intmax_t next;
    char *name;
    char text[64];

    if (!value.name) {
        p->error = "increment or decrement requires a variable";
        return result;
    }
    if (!evaluate)
        return result;
    next = checked(p, increment ? A_ADD : A_SUB, value.number, 1);
    if (p->error)
        return result;
    name = strndup(value.name, value.length);
    if (!name || snprintf(text, sizeof(text), "%" PRIdMAX, next) < 0
        || !sh_var_set(p->state, name, text, false))
        p->error = "cannot update variable";
    free(name);
    if (prefix)
        result.number = next;
    return result;
}

static struct value expression(struct parser *p, int precedence, bool evaluate);

static struct value primary(struct parser *p, bool evaluate)
{
    struct value value = {0};

    skip_space(p);
    if (*p->input == '(') {
        p->input++;
        value = expression(p, 1, evaluate);
        skip_space(p);
        if (*p->input != ')')
            p->error = "expected closing parenthesis";
        else
            p->input++;
    } else if (digit_name((unsigned char)*p->input, true)) {
        value.name = p->input++;
        while (digit_name((unsigned char)*p->input, false))
            p->input++;
        value.length = (size_t)(p->input - value.name);
        if (evaluate)
            value.number = read_variable(p, value);
    } else {
        const char *end;

        value.number = read_number(p, p->input, &end);
        p->input = end;
    }
    return value;
}

static struct value operand(struct parser *p, bool evaluate)
{
    const struct operator *op = peek(p);
    struct value result = {0};

    if (p->depth >= 128) {
        p->error = "expression nesting is too deep";
        return result;
    }
    p->depth++;
    if (op && (op->kind == A_ADD || op->kind == A_SUB || op->kind == A_INC || op->kind == A_DEC)) {
        p->input += strlen(op->text);
        result = operand(p, evaluate);
        if (!p->error && (op->kind == A_INC || op->kind == A_DEC))
            result = change(p, result, op->kind == A_INC, true, evaluate);
        else if (!p->error && evaluate && op->kind == A_SUB)
            result.number = checked(p, A_SUB, 0, result.number);
        result.name = NULL;
    } else {
        result = primary(p, evaluate);
        op = peek(p);
        if (!p->error && op && (op->kind == A_INC || op->kind == A_DEC)) {
            p->input += strlen(op->text);
            result = change(p, result, op->kind == A_INC, false, evaluate);
        }
    }
    p->depth--;
    return result;
}

static struct value expression(struct parser *p, int precedence, bool evaluate)
{
    struct value left = operand(p, evaluate);

    while (!p->error) {
        const struct operator *op = peek(p);
        struct value right;
        bool evaluate_right;

        if (!op || op->precedence < precedence)
            break;
        p->input += strlen(op->text);
        evaluate_right = evaluate && !(op->kind == A_AND && left.number == 0)
            && !(op->kind == A_OR && left.number != 0);
        right = expression(p, op->precedence + 1, evaluate_right);
        if (evaluate && !p->error)
            left.number = checked(p, op->kind, left.number, evaluate_right ? right.number : 0);
        left.name = NULL;
    }
    return left;
}

bool sh_arithmetic(struct sh_state *state, const char *source, intmax_t *result)
{
    struct parser parser = {.state = state, .input = source};
    struct value value;

    skip_space(&parser);
    if (!*parser.input) {
        *result = 0;
        return true;
    }
    value = expression(&parser, 1, true);
    skip_space(&parser);
    if (parser.error || *parser.input) {
        fprintf(stderr, "42sh: arithmetic: %s\n", parser.error ? parser.error : "unexpected token");
        return false;
    }
    *result = value.number;
    return true;
}
