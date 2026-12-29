#include "arithmetic.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

static struct sh_state state;

static void set(const char *name, const char *value)
{
    assert(sh_var_set(&state, name, value, false));
}

static intmax_t eval(const char *source)
{
    intmax_t result = 0;
    const char *error = NULL;

    assert(sh_evaluate_arithmetic(&state, &state, source, &result, &error));
    return result;
}

static bool fails(const char *source)
{
    intmax_t result = 0;
    const char *error = NULL;

    return !sh_evaluate_arithmetic(&state, &state, source, &result, &error);
}

static void test_values(void)
{
    assert(eval("1") == 1);
    assert(eval("0") == 0);
    assert(eval(" 42 ") == 42);
    assert(eval("") == 0);
    assert(eval("1+2") == 3);
    assert(eval("12 + 14 / 3 * 2 - 7 % 4") == 17);
    assert(eval("(2 + 3) * -2") == -10);
    assert(eval("2 * 3 + 4") == 10);
    assert(eval("2--1") == 3);
    assert(eval("2 - -1") == 3);
    assert(eval("10 - 3 - 2") == 5);
    assert(eval("100 / 10 / 2") == 5);
    assert(eval("7 % 3") == 1);
    assert(eval("-5 % 3") == -2);
    assert(eval("-5 / 2") == -2);
    assert(eval("5 / 2") == 2);
    assert(eval("-0") == 0);
    assert(eval("+5") == 5);
    assert(eval("1 - -1") == 2);
    assert(eval("1 - - 1") == 2);
    assert(eval("1+-1") == 0);
    assert(eval("1 + +1") == 2);
    assert(eval(" 010 ") == 8);
    assert(eval("0x10") == 16);
    assert(eval("0x1f") == 31);
    assert(eval("010 + 0x10") == 24);
}

static void test_comparisons(void)
{
    assert(eval("2 < 3") == 1);
    assert(eval("3 < 2") == 0);
    assert(eval("2 <= 2") == 1);
    assert(eval("3 <= 2") == 0);
    assert(eval("2 > 1") == 1);
    assert(eval("1 > 2") == 0);
    assert(eval("2 >= 2") == 1);
    assert(eval("1 >= 2") == 0);
    assert(eval("2 == 2") == 1);
    assert(eval("2 == 3") == 0);
    assert(eval("2 != 3") == 1);
    assert(eval("2 != 2") == 0);
    assert(eval("1 == 1 > 0") == 1);
    assert(eval("5 > 3 == 1") == 1);
    assert(eval("1 && 1") == 1);
    assert(eval("1 && 0") == 0);
    assert(eval("0 || 1") == 1);
    assert(eval("0 || 0") == 0);
    assert(eval("3 && 4") == 1);
    assert(eval("1 || 1/0") == 1);
    assert(eval("0 && 1/0") == 0);
}

static void test_conditional(void)
{
    assert(eval("1 ? 2 : 3") == 2);
    assert(eval("0 ? 2 : 3") == 3);
    assert(eval("1 ? 2 : 3 ? 4 : 5") == 2);
    assert(eval("0 ? 2 : 3 ? 4 : 5") == 4);
    assert(eval("0 ? 1/0 : 2") == 2);
    assert(eval("1 ? 2 : 1/0") == 2);
}

static void test_bitwise(void)
{
    assert(eval("5 & 3") == 1);
    assert(eval("5 | 3") == 7);
    assert(eval("5 ^ 3") == 6);
    assert(eval("~5") == -6);
    assert(eval("~0") == -1);
    assert(eval("!5") == 0);
    assert(eval("!0") == 1);
    assert(eval("1 << 4") == 16);
    assert(eval("256 >> 4") == 16);
    assert(eval("-1 >> 1") == -1);
    assert(eval("-8 >> 2") == -2);
    assert(eval("1 | 2 & 3") == 3);
    assert(eval("1 ^ 2 | 4") == 7);
    assert(eval("2 + 3 * 4") == 14);
    assert(eval("1 << 2 + 1") == 8);
    assert(fails("1 << 64"));
    assert(fails("1 << -1"));
    assert(fails("1 >> 64"));
    assert(fails("1 >> -1"));
    assert(fails("1 << 63 + 1"));
    assert(fails("1 << 63"));
}

static void test_assignment(void)
{
    intmax_t result = 0;
    const char *error = NULL;

    set("a", "5");
    assert(eval("a = 3") == 3);
    assert(strcmp(sh_var_find(&state, "a")->value, "3") == 0);
    assert(eval("a += 2") == 5);
    assert(eval("a -= 1") == 4);
    assert(eval("a *= 2") == 8);
    assert(eval("a /= 4") == 2);
    assert(eval("a %= 2") == 0);
    assert(eval("a <<= 3") == 0);
    assert(eval("a >>= 1") == 0);
    assert(fails("a <<= 64"));
    assert(eval("a &= 6") == 0);
    assert(eval("a |= 5") == 5);
    assert(eval("a ^= 3") == 6);
    assert(strcmp(sh_var_find(&state, "a")->value, "6") == 0);
    assert(eval("b = c = 4") == 4);
    assert(eval("c") == 4);
    assert(eval("a = 1 + 2") == 3);
    /* An assignment needs a variable. */
    assert(fails("1 = 2"));
    assert(fails("(a) = 2"));
    assert(fails("a = "));
    /* A division by zero is an error, also in an assignment. */
    assert(fails("a /= 0"));
    /* A read-only state cannot change a variable. */
    assert(!sh_evaluate_arithmetic(&state, NULL, "a = 1", &result, &error));
    assert(error != NULL);
    assert(strcmp(sh_var_find(&state, "a")->value, "3") == 0);
    /* A short circuit keeps the assignment from happening. */
    set("d", "0");
    assert(eval("d && (d = 1)") == 0);
    assert(strcmp(sh_var_find(&state, "d")->value, "0") == 0);
    set("d", "1");
    assert(eval("d || (d = 2)") == 1);
    assert(strcmp(sh_var_find(&state, "d")->value, "1") == 0);
    /* Between a "?" and a ":" there is a whole expression. */
    set("e", "0");
    assert(eval("1 ? e = 2 : 3") == 2);
    assert(strcmp(sh_var_find(&state, "e")->value, "2") == 0);
    assert(eval("0 ? e = 3 : 4") == 4);
    assert(strcmp(sh_var_find(&state, "e")->value, "2") == 0);
}

/* A long expression must fail with a message, not with a crash. */
static void test_depth(void)
{
    size_t count = 100000;
    size_t used = 0;
    char *signs = malloc(count * 2 + 2);
    char *nested = malloc(count * 4 + 8);
    char *chain = malloc(count * 2 + 2);
    intmax_t result = 0;
    const char *error = NULL;

    assert(signs && nested && chain);
    for (size_t i = 0; i < count; i++) {
        signs[2 * i] = '-';
        signs[2 * i + 1] = ' ';
    }
    strcpy(signs + count * 2, "1");
    assert(!sh_evaluate_arithmetic(&state, &state, signs, &result, &error));
    assert(error != NULL);

    nested[used++] = '1';
    for (size_t i = 0; i < count; i++) {
        memcpy(nested + used, "?2:1", 4);
        used += 4;
    }
    strcpy(nested + used, "?2:3");
    assert(!sh_evaluate_arithmetic(&state, &state, nested, &result, &error));
    assert(error != NULL);

    /* A long chain of assignments must fail in the same way. */
    for (size_t i = 0; i < count; i++) {
        chain[2 * i] = 'x';
        chain[2 * i + 1] = '=';
    }
    strcpy(chain + count * 2, "1");
    assert(!sh_evaluate_arithmetic(&state, &state, chain, &result, &error));
    assert(error != NULL);

    free(signs);
    free(nested);
    free(chain);
}

static void test_variables(void)
{
    assert(eval("v") == 0);
    set("v", "5");
    assert(eval("v") == 5);
    assert(eval("v + 1") == 6);
    assert(eval("v * 2") == 10);
    assert(eval("v++") == 5);
    assert(strcmp(sh_var_find(&state, "v")->value, "6") == 0);
    assert(eval("v--") == 6);
    assert(strcmp(sh_var_find(&state, "v")->value, "5") == 0);
    assert(eval("++v") == 6);
    assert(strcmp(sh_var_find(&state, "v")->value, "6") == 0);
    assert(eval("--v") == 5);
    assert(strcmp(sh_var_find(&state, "v")->value, "5") == 0);
    assert(eval("v++ + v++") == 11);
    assert(strcmp(sh_var_find(&state, "v")->value, "7") == 0);
    set("empty", "");
    assert(eval("empty") == 0);
    assert(eval("empty + 1") == 1);
    set("hex", "0x10");
    assert(eval("hex") == 16);
    set("oct", "010");
    assert(eval("oct") == 8);
}

static void test_side_effects(void)
{
    intmax_t result = 0;
    const char *error = NULL;

    set("a", "1");
    assert(eval("a++ + a++") == 3);
    assert(strcmp(sh_var_find(&state, "a")->value, "3") == 0);
    /* A variable that is not set is created by an increment. */
    sh_var_unset(&state, "fresh");
    assert(eval("fresh++") == 0);
    assert(strcmp(sh_var_find(&state, "fresh")->value, "1") == 0);
    /* A read-only state cannot change a variable. */
    set("ro", "1");
    assert(!sh_evaluate_arithmetic(&state, NULL, "ro++", &result, &error));
    assert(error != NULL);
    assert(strcmp(sh_var_find(&state, "ro")->value, "1") == 0);
    assert(sh_evaluate_arithmetic(&state, NULL, "ro + 1", &result, &error));
    assert(result == 2);
}

static void test_errors(void)
{
    assert(fails("1 / 0"));
    assert(fails("1 % 0"));
    assert(fails("2 +"));
    assert(fails("3++"));
    assert(fails("(1"));
    assert(fails("1)"));
    assert(fails("&& 1"));
    assert(fails("1 1"));
    assert(fails("9223372036854775807 + 1"));
    assert(fails("-9223372036854775807 - 2"));
    assert(fails("99999999999999999999"));
}

int main(void)
{
    assert(sh_state_init(&state, NULL));
    test_values();
    test_comparisons();
    test_conditional();
    test_bitwise();
    test_assignment();
    test_depth();
    test_variables();
    test_side_effects();
    test_errors();
    sh_state_destroy(&state);
    return 0;
}
