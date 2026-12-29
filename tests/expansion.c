/*
 *   cc -std=c11 -Iinclude -D_POSIX_C_SOURCE=200809L tests/expansion.c src/vars.c \
 *      src/lexer.c
 *   ./a.out DIRECTORY
 *
 * Includes src/expand.c, so do not link it too: its allocations are counted
 * and made to fail. DIRECTORY receives a fixed set of fixture files, which are
 * reused and never removed. Command substitutions are not run here but
 * replaced by their own text; tests/expansion.sh and tests/groups.sh run them.
 */
#include "expansion.h"
#include "heredoc.h"
#include "options.h"
#include "trap.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static size_t live_blocks;
static unsigned captures;
static size_t fail_at; /* Fail the nth allocation from now; 0 disables. */

static void *test_realloc(void *old, size_t size)
{
    void *block;

    if (fail_at > 0 && --fail_at == 0)
        return NULL;
    block = realloc(old, size);
    live_blocks += block != NULL && old == NULL;
    return block;
}

static void *test_malloc(size_t size)
{
    return test_realloc(NULL, size);
}

static char *test_strndup(const char *text, size_t length)
{
    char *copy;

    if (length > strlen(text))
        length = strlen(text);
    copy = test_malloc(length + 1);
    if (copy) {
        memcpy(copy, text, length);
        copy[length] = '\0';
    }
    return copy;
}

static char *test_strdup(const char *text)
{
    return test_strndup(text, strlen(text));
}

static void test_free(void *block)
{
    live_blocks -= block != NULL;
    free(block);
}

#undef strdup
#undef strndup
#define malloc test_malloc
#define realloc test_realloc
#define strdup test_strdup
#define strndup test_strndup
#define free test_free
#include "../src/expand.c"

/* The output is the command after its first byte, a digit for the status. */
char *sh_capture_substitution(const struct sh_state *read_only, const char **raw,
    int *status)
{
    bool backtick = **raw == '`';
    const char *start = *raw + (backtick ? 1 : 2);
    const char *close = backtick ? strchr(start, '`') : sh_substitution_text_end(*raw);

    (void)read_only;
    captures++;
    if (!close)
        return NULL;
    *raw = backtick ? close + 1 : close;
    if (!backtick)
        close--;
    if (status)
        *status = *start - '0';
    return strndup(start + 1, (size_t)(close - start) - 1);
}

/* Options are not linked here: none is on. */
void sh_option_letters(const struct sh_state *state, char letters[SH_OPTION_LETTERS])
{
    letters[0] = state->interactive ? 'i' : '\0';
    letters[1] = '\0';
}

/* Traps matter only to children that run a list, so they are not linked. */
bool sh_trap_is_set(int signal)
{
    (void)signal;
    return false;
}

void sh_trap_reset_in_child(struct sh_state *state)
{
    (void)state;
}

void sh_redir_close_saved_in_child(void)
{
}

int sh_trap_run_exit(struct sh_state *state, int status)
{
    (void)state;
    return status;
}

/* The evaluator of the shell is not linked here; no list is ever run. */
bool sh_eval_text(struct sh_state *state, const char *text)
{
    (void)state;
    (void)text;
    return false;
}

#undef malloc
#undef realloc
#undef strdup
#undef strndup
#undef free

static struct sh_state state;
static unsigned checks;
static unsigned failures;

static void check(bool ok, const char *what, const char *raw)
{
    checks++;
    if (ok)
        return;
    failures++;
    printf("FAIL %s: %s\n", what, raw);
}

static void set(const char *name, const char *value)
{
    if (!sh_var_set(&state, name, value, false))
        abort();
}

static void reset(void)
{
    sh_state_destroy(&state);
    set("HOME", "/home/me");
    set("x", "value");
    set("sp", " a  b ");
    set("e", "");
    set("star", "*.c");
    set("path", "/usr/local/lib.tar.gz");
    state.last_status = 42;
}

/* Fields as [a][b]; "!" when the expansion fails. */
static void fields(const char *raw, const char *expected)
{
    struct sh_fields result = {0};
    char text[2048] = "";
    size_t length = 0;

    if (!sh_expand_fields(&state, raw, &result, NULL)) {
        strcpy(text, "!");
    } else {
        for (size_t i = 0; i < result.count; i++)
            length += (size_t)snprintf(text + length, sizeof text - length,
                "[%s]", result.items[i]);
        check(!result.items || !result.items[result.count], "terminator", raw);
    }
    check(strcmp(text, expected) == 0, "fields", raw);
    if (strcmp(text, expected) != 0)
        printf("  want %s\n  got  %s\n", expected, text);
    sh_fields_destroy(&result);
    check(live_blocks == 0, "leak", raw);
}

/* A null expectation means failure. */
static void string(char *actual, const char *expected, const char *raw)
{
    bool same = expected ? actual && strcmp(actual, expected) == 0 : !actual;

    check(same, "string", raw);
    if (!same)
        printf("  want %s\n  got  %s\n", expected ? expected : "failure",
            actual ? actual : "failure");
    test_free(actual);
    check(live_blocks == 0, "leak", raw);
}

static void test_quotes(void)
{
    reset();
    fields("plain", "[plain]");
    fields("a'b c'\"d e\"f\\ g", "[ab cd ef g]");
    fields("''", "[]");
    fields("\"\"", "[]");
    fields("\"$u\"", "[]");
    fields("$u", "");
    fields("$u$e", "");
    fields("$u''", "[]");
    fields("'$x ${x}'", "[$x ${x}]");
    fields("\"\\$x \\a \\\\ \\\"\"", "[$x \\a \\ \"]");
    fields("\\$x", "[$x]");
    fields("a\\\nb\"c\\\nd\"", "[abcd]");
    fields("$ $", "[$ $]");
    fields("$x$x-${x}s$?${?}", "[valuevalue-values4242]");
    fields("a'b", "!");
    fields("a\"b", "!");
}

static void test_splitting(void)
{
    reset();
    fields("$sp", "[a][b]");
    fields("\"$sp\"", "[ a  b ]");
    fields("x${sp}y", "[x][a][b][y]");
    fields("''$sp\"\"", "[][a][b][]");
    fields("$sp$sp", "[a][b][a][b]");
    fields("a\\ b' 'c", "[a b c]");
    set("v", "a:b c");
    fields("$v", "[a:b][c]");
    set("IFS", ":");
    fields("$v", "[a][b c]");
    fields("a:b", "[a:b]");
    set("v", ":a::b:");
    fields("$v", "[][a][][b]");
    set("v", ":");
    fields("$v", "[]");
    fields("$v$v", "[][]");
    set("IFS", " :");
    set("v", "  a : b  c: :d  ");
    fields("$v", "[a][b][c][][d]");
    set("v", " :a");
    fields("$v", "[][a]");
    set("IFS", "");
    fields("$sp", "[ a  b ]");
    fields("$e", "");
    sh_var_unset(&state, "IFS");
    if (!sh_var_export(&state, "IFS"))
        abort();
    fields("$sp", "[a][b]");
}

static void test_defaults(void)
{
    reset();
    fields("${x:-no} ", "[value ]");
    fields("${u:-a b}", "[a][b]");
    fields("${u:-'a b' c\\ d}", "[a b][c d]");
    fields("\"${u:-a b}\"", "[a b]");
    fields("\"${u:-'a'}\"", "['a']");
    fields("\"${u:-\"a b\"}\"", "[a b]");
    fields("\"${u:-\\}}\"", "[}]");
    fields("${u:-\\}}${u:-'}'}", "[}}]");
    fields("${u:-}", "");
    fields("${u:-''}", "[]");
    fields("${e:-d}${e-d}${u-d}", "[dd]");
    fields("${e:+a}${e+b}${u:+c}${u+d}${x:+e f}", "[be][f]");
    fields("${u:-${v:-$x}}", "[value]");
    fields("${?:-no}", "[42]");
    fields("${u:-~/f}\"${u:-~}\"", "[/home/me/f~]");

    fields("${n:=one two}", "[one][two]");
    fields("\"$n\"", "[one two]");
    fields("${n:=other}", "[one][two]");
    fields("\"${e:=\"q  q\"}\"$e", "[q  qq][q]");
    fields("${m='a  b'}", "[a][b]");
    fields("\"$m\"", "[a  b]");
    fields("${?:=1}${1:=a}", "!");

    fields("${x:?no}", "[value]");
    fields("${u:?message $x}", "!");
    fields("${u?}", "!");
    reset();
    fields("${e?}", "");
    fields("${e:?}", "!");

    /* Words that are not needed have no effect, but must be well formed. */
    fields("${x:-${n:=1}${u:?no}}${u:+${n:=1}}", "[value]");
    check(!sh_var_find(&state, "n"), "unused word assigned", "n");
    fields("${x:-'}'}${x:-\"}\"}${u:+${x}}", "[valuevalue]");
    fields("${x:-'}", "!");
}

static void test_length_and_trim(void)
{
    reset();
    fields("${#x}${#u}${#?}", "[502]");
    fields("\"${#sp}\"", "[6]");
    fields("${path#*/}", "[usr/local/lib.tar.gz]");
    fields("${path##*/}", "[lib.tar.gz]");
    fields("${path%.*}", "[/usr/local/lib.tar]");
    fields("${path%%.*}", "[/usr/local/lib]");
    fields("${path%/*}${x%}${x##}${x%nomatch}", "[/usr/localvaluevaluevalue]");
    fields("${x%%*}${x##*}${u#a}", "");
    fields("${x#[!a-u]}${x%[a-e]}", "[aluevalu]");
    set("v", "a*b*c");
    fields("\"${v#*'*'}\"", "[b*c]");
    fields("\"${v##*\\*}\"", "[c]");
    fields("\"${v%%\"*\"*}\"", "[a]");
    set("p", "*b");
    fields("\"${v#$p}\"", "[*c]");
    fields("\"${v#\"$p\"}\"", "[a*b*c]");
    set("v", "a}b");
    fields("${v#a\\}}${v%'}b'}", "[ba]");
    fields("\"${v%'}b'}\"", "[a]");
    set("v", "a-b]c");
    fields("${v##*[']-']}${v#a['a-z']}", "[cb]c]");
    set("v", "one two");
    fields("${v%o}", "[one][tw]");
    set("v", "/home/me/x");
    fields("${v#~}", "[/x]");
    set("v", "");
    fields("${v#${v:=ab}}-$v", "[-ab]");

    fields("${", "!");
    fields("${}", "!");
    fields("${x", "!");
    fields("${x:}", "!");
    fields("${x!}", "!");
    fields("${#x:-a}", "!");
    fields("${#}", "[0]");
    fields("${-a}", "!");
    fields("${x:-a", "!");
}

static void test_tilde(void)
{
    const struct passwd *root = getpwnam("root");
    char expected[1024];

    /* Later lookups may overwrite the entry. */
    if (root)
        snprintf(expected, sizeof expected, "[%s/x]", root->pw_dir);
    reset();
    fields("~", "[/home/me]");
    fields("~/a", "[/home/me/a]");
    fields("a~", "[a~]");
    fields("\\~/a'~'\"~\"", "[~/a~~]");
    fields("~'/a'", "[~/a]");
    fields("\"\"~", "[~]");
    fields("~$x", "[~value]");
    fields("~no_such_user/a", "[~no_such_user/a]");
    fields("a:~", "[a:~]");
    set("HOME", "/a b/*");
    fields("~/c", "[/a b/*/c]");
    if (root)
        fields("~root/x", expected);
    set("HOME", "/h");
    string(sh_expand_assignment(&state, "~/a:~:b~:~/c", NULL), "/h/a:/h:b~:/h/c",
        "assignment");
    string(sh_expand_assignment(&state, "a:'~':\\~\":~\"", NULL), "a:~:~:~",
        "quoted assignment");
    string(sh_expand_assignment(&state, "$sp*", NULL), " a  b *", "assignment");
    string(sh_expand_string(&state, "~/a:~"), "/h/a:~", "string");
}

static void test_pathnames(void)
{
    reset();
    fields("*.c", "[a.c][b.c]");
    fields("?.[ch]", "[a.c][a.h][b.c]");
    fields("[!a]*.c", "[b.c]");
    fields("[a-b].h", "[a.h]");
    fields("*", "[*x][[z]][a.c][a.h][b.c][d][dash-][q r][sub]");
    fields(".h*", "[.hidden]");
    /* Patterns do not match "." and "..", but literal ones stay. */
    fields(".*", "[.hidden]");
    fields("./.*", "[./.hidden]");
    fields(".*/a.c", "[.*/a.c]");
    fields(".[.]", "[.[.]]");
    fields("./b.*", "[./b.c]");
    fields("sub/../b.*", "[sub/../b.c]");
    fields("*/*.c", "[sub/s.c]");
    fields("sub/", "[sub/]");
    fields("*.none", "[*.none]");
    fields("a.\\*", "[a.*]");
    fields("'*'.c\"*\"", "[*.c*]");
    fields("'*'*", "[*x]");
    fields("\\**", "[*x]");
    fields("\\[*", "[[z]]");
    fields("[[]*", "[[z]]");
    fields("[a'-'b].c", "[a.c][b.c]");
    fields("[a'-'c].c", "[a.c]");
    fields("dash[a'-'z]", "[dash-]");
    fields("['!'a].c", "[a.c]");
    fields("[\\!a].c", "[a.c]");
    fields("[a", "[[a]");
    fields("[]", "[[]]");
    fields("q*", "[q r]");
    fields("$star", "[a.c][b.c]");
    fields("\"$star\"", "[*.c]");
    fields("$star$sp", "[a.c][b.c][a][b]");
    fields("${u:-*.c}", "[a.c][b.c]");
    fields("${u:-'*'.c}", "[*.c]");
    fields("\"${u:-*.c}\"", "[*.c]");
    set("v", "*.h *.none");
    fields("$v", "[a.h][*.none]");
    set("v", "\\*");
    fields("$v", "[\\*]");
    set("IFS", "");
    set("v", "* *");
    fields("$v", "[q r]");
    string(sh_expand_string(&state, "*.c"), "*.c", "string pathname");
}

/* The read-only functions that other modules already use. */
static void test_read_only(void)
{
    reset();
    string(sh_expand_word(&state, "$sp'*'${x}~\\a\"\\$\""), " a  b *value~a$",
        "word");
    string(sh_expand_word(&state, ""), "", "empty");
    string(sh_expand_word(&state, "a\\"), "a\\", "lone backslash");
    string(sh_expand_word(&state, "~/f"), "/home/me/f", "word tilde");
    string(sh_expand_word(&state, "${u:-a  b}${x:=c}"), "a  bvalue", "forms");
    string(sh_expand_word(&state, "${u:=c}"), NULL, "read-only assignment");
    string(sh_expand_word(&state, "$((x++))"), NULL, "read-only arithmetic");
    string(sh_expand_word(&state, "$((x = 1))"), NULL, "read-only assignment");
    string(sh_expand_word(&state, "$((x+1))"), "1", "read-only arithmetic value");
    check(strcmp(sh_var_find(&state, "x")->value, "value") == 0,
        "read-only arithmetic state", "x");
    string(sh_expand_word(&state, "${u:?}"), NULL, "error");
    string(sh_expand_word(&state, "'a"), NULL, "quote");
    check(!sh_var_find(&state, "u"), "read-only state", "u");

    string(sh_expand_heredoc(&state, "'$x' \"${x}\" ~ * \\$x \\\\ \\a \\\" $\n"
        "$sp|a\\\nb\n"), "'value' \"value\" ~ * $x \\ \\a \\\" $\n a  b |ab\n",
        "heredoc");
    string(sh_expand_heredoc(&state, "${u:-\"a b\"}${path##*/}${u:-'}"),
        "a blib.tar.gz'", "heredoc forms");
    string(sh_expand_heredoc(&state, "${x"), NULL, "heredoc error");
}

static void test_substitution(void)
{
    struct sh_fields result = {0};
    int status = 7;

    reset();
    fields("$(0 a  b )c", "[a][b][c]");
    fields("\"$(0 a  b )\"", "[ a  b ]");
    fields("`0a b`\"`0a b`\"", "[a][ba b]");
    fields("$(0*.c)", "[a.c][b.c]");
    fields("\"$(0*.c)\"", "[*.c]");
    fields("$(0)", "");
    fields("\"$(0)\"", "[]");
    fields("$(0$x ')' \"~\")", "[$x][')'][\"~\"]");
    fields("${u:-$(0a b)}", "[a][b]");
    fields("\"${u:-`0a b`}\"", "[a b]");
    fields("${path%$(0.gz)}", "[/usr/local/lib.tar]");
    fields("${u:=$(0a}b)}$u", "[a}ba}b]");
    fields("$((1+2))", "[3]");
    fields("\\$(0a)", "[$(0a)]");
    fields("a:~$(0a)", "[a:~a]");
    fields("$(0", "!");
    fields("`0", "!");

    /* Words that are not needed are not run. */
    captures = 0;
    fields("${x:-$(0a}b)c}", "[value]");
    fields("${x:-`0a}\\`b`c}\"${e:+$(0})}\"", "[value]");
    check(captures == 0, "skipped substitution", "${x:-$(...)}");

    string(sh_expand_word(&state, "$(0 a )"), " a ", "word substitution");
    string(sh_expand_heredoc(&state, "\"$(0\"a\")\" `0b`"), "\"\"a\"\" b",
        "heredoc substitution");
    string(sh_expand_assignment(&state, "$(3a  *)$(5):~", &status),
        "a  *:/home/me", "assignment substitution");
    check(status == 5, "status of the last substitution", "$(3a)$(5)");
    string(sh_expand_assignment(&state, "$x", &status), "value", "no substitution");
    check(status == 5, "status without substitution", "$x");
    check(sh_expand_fields(&state, "$(4)", &result, &status) && !result.count
        && status == 4, "status of fields", "$(4)");
    sh_fields_destroy(&result);
}

static void test_arithmetic(void)
{
    reset();
    fields("$((1+2))", "[3]");
    fields("\"$((1+2))\"", "[3]");
    fields("$(( 3 * 4 ))", "[12]");
    fields("${u:-$((1+1))}", "[2]");
    fields("$((x+1))", "[1]");
    fields("$(( 08 + 1 ))", "!");
    fields("$((1+2", "!");
    fields("$((1/0))", "!");
    fields("\\$((1+2))", "[$((1+2))]");
    fields("'$((1+2))'", "[$((1+2))]");
    /* A change of a variable is kept in the shell. */
    fields("$((c++))", "[0]");
    check(sh_var_find(&state, "c") && strcmp(sh_var_find(&state, "c")->value,
        "1") == 0, "change of a variable", "$((c++))");
}

static void test_vector(void)
{
    struct sh_fields result = {0};
    char *deep;
    size_t used = 0;

    reset();
    check(sh_expand_fields(&state, "$u", &result, NULL) && result.count == 0
        && sh_expand_fields(&state, "a", &result, NULL)
        && sh_expand_fields(&state, "$sp", &result, NULL) && result.count == 3
        && strcmp(result.items[2], "b") == 0 && !result.items[3],
        "append to vector", "a $sp");
    check(!sh_expand_fields(&state, "${u:?}", &result, NULL) && result.count == 3,
        "failure keeps earlier fields", "${u:?}");
    sh_fields_destroy(&result);
    check(!result.items && !result.count && !live_blocks, "destroy", "");

    /* Nesting is limited rather than exhausting the C stack. */
    deep = malloc(500001);
    if (!deep)
        abort();
    while (used < 500000) {
        memcpy(deep + used, "${u:-", 5);
        used += 5;
    }
    deep[used] = '\0';
    check(!sh_expand_fields(&state, deep, &result, NULL), "nesting", "${u:-...");
    sh_fields_destroy(&result);
    /* A long pattern is matched, and stays if there is no such file. */
    memset(deep, '*', used);
    deep[used - 1] = '\001';
    check(sh_expand_fields(&state, deep, &result, NULL) && result.count == 1
        && strlen(result.items[0]) == used, "long pattern", "***...");
    sh_fields_destroy(&result);
    free(deep);
    check(live_blocks == 0, "leak", "vector");
}

static void test_allocation_failures(void)
{
    static const char *const raws[] = {
        "a", "$sp\"${u:-$x}\"", "~/x~root", "${path%%.*}${#x}", "${n:=$sp}*.c",
        "${u:?a}", "$(0a b)\"${u:-`0c`}\"",
    };

    for (size_t i = 0; i < sizeof raws / sizeof *raws; i++) {
        size_t nth = 0;
        bool injected;

        do {
            struct sh_fields result = {0};
            bool ok;

            reset();
            fail_at = ++nth;
            ok = sh_expand_fields(&state, raws[i], &result, NULL);
            injected = fail_at == 0;
            fail_at = 0;
            check(!injected || !ok, "allocation failure reported", raws[i]);
            sh_fields_destroy(&result);
            check(live_blocks == 0, "allocation failure leak", raws[i]);
        } while (injected);
        check(nth > 2, "allocations were reached", raws[i]);
    }
}

static bool make_fixtures(const char *directory)
{
    static const char *const files[] = {
        "a.c", "a.h", "b.c", "d", "dash-", "*x", "[z]", "q r", ".hidden",
        "sub/s.c",
    };

    if ((mkdir(directory, 0700) < 0 && errno != EEXIST) || chdir(directory) < 0
        || (mkdir("sub", 0700) < 0 && errno != EEXIST))
        return false;
    for (size_t i = 0; i < sizeof files / sizeof *files; i++) {
        int fd = open(files[i], O_WRONLY | O_CREAT, 0600);

        if (fd < 0)
            return false;
        close(fd);
    }
    return true;
}

int main(int argc, char **argv)
{
    /* The diagnostics are expected; failures are printed on stdout. */
    if (argc != 2 || !make_fixtures(argv[1])
        || !freopen("/dev/null", "w", stderr)) {
        printf("usage: %s FIXTURE_DIRECTORY\n", argv[0]);
        return 2;
    }
    test_quotes();
    test_splitting();
    test_defaults();
    test_length_and_trim();
    test_tilde();
    test_pathnames();
    test_read_only();
    test_substitution();
    test_arithmetic();
    test_vector();
    test_allocation_failures();
    sh_state_destroy(&state);
    printf("expansion: %u checks, %u failures\n", checks, failures);
    return failures != 0;
}
