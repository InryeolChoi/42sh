#include "arithmetic.h"

#include <assert.h>
#include <string.h>

static void expect(struct sh_state *state, const char *source, intmax_t expected)
{
    intmax_t result;

    assert(sh_arithmetic(state, source, &result));
    assert(result == expected);
}

int main(void)
{
    struct sh_state state;
    intmax_t value;

    assert(sh_state_init(&state, NULL));
    expect(&state, "12 + 14 / 3 * 2 - 7 % 4", 17);
    expect(&state, "2 < 3 && 3 <= 3 && 4 >= 1 && 4 > 0", 1);
    expect(&state, "2 == 2 && 2 != 3", 1);
    expect(&state, "0 && 1 / 0", 0);
    expect(&state, "9 || ++a", 1);
    assert(!sh_var_find(&state, "a"));
    expect(&state, "++a + a++", 2);
    expect(&state, "--a + a--", 2);
    assert(strcmp(sh_var_find(&state, "a")->value, "0") == 0);
    expect(&state, "(2 + 3) * -2", -10);
    assert(!sh_arithmetic(&state, "1 / 0", &value));
    assert(!sh_arithmetic(&state, "2 +", &value));
    assert(!sh_arithmetic(&state, "3++", &value));
    sh_state_destroy(&state);
    return 0;
}
