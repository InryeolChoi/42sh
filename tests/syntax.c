/*
 * Self-contained: the sources are included so that allocation can be counted
 * and made to fail. Do not also link src/lexer.c or src/parser.c.
 *   cc -std=c11 -Iinclude tests/syntax.c -o syntax && ./syntax
 */
#include "shell.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static size_t live_blocks;
static size_t fail_at; /* Fail the nth allocation from now; 0 disables. */

static bool should_fail(void)
{
    return fail_at > 0 && --fail_at == 0;
}

static void *test_malloc(size_t size)
{
    void *block = should_fail() ? NULL : malloc(size);

    live_blocks += block != NULL;
    return block;
}

static void *test_calloc(size_t count, size_t size)
{
    void *block = should_fail() ? NULL : calloc(count, size);

    live_blocks += block != NULL;
    return block;
}

static void *test_realloc(void *old, size_t size)
{
    void *block = should_fail() ? NULL : realloc(old, size);

    live_blocks += block != NULL && old == NULL;
    return block;
}

static void test_free(void *block)
{
    live_blocks -= block != NULL;
    free(block);
}

#define malloc test_malloc
#define calloc test_calloc
#define realloc test_realloc
#define free test_free
#include "../src/lexer.c"
#include "../src/parser.c"
#undef malloc
#undef calloc
#undef realloc
#undef free

static unsigned checks;
static unsigned failures;

static void check(bool ok, const char *what, const char *source)
{
    checks++;
    if (ok)
        return;
    failures++;
    fprintf(stderr, "FAIL %s: [%s]\n", what, source);
}

static const char *const token_names[] = {
    "", "NL", ";", "&", "&&", "||", "|", "<", ">", ">>", "<<", "<<-", "<&", ">&",
    "END", "(", ")"
};

static char dump[4096];
static size_t dump_len;

static void put(const char *format, ...)
{
    va_list args;
    int written;

    va_start(args, format);
    written = vsnprintf(dump + dump_len, sizeof dump - dump_len, format, args);
    va_end(args);
    if (written < 0 || (size_t)written >= sizeof dump - dump_len)
        abort();
    dump_len += (size_t)written;
}

static void put_node(const struct sh_node *node)
{
    static const char *const names[] = {"", "seq", "async", "and", "or", "pipe", "sub", "group"};

    if (node->kind != SH_COMMAND) {
        put("(%s ", names[node->kind]);
        put_node(node->left);
        if (node->right) {
            put(" ");
            put_node(node->right);
        }
        put(")");
        return;
    }
    put("{");
    for (size_t i = 0; i < node->word_count; i++)
        put("%s[%s]", i ? " " : "", node->words[i]);
    if (node->words[node->word_count] != NULL)
        put(" UNTERMINATED");
    for (const struct sh_redir *r = node->redirs; r; r = r->next)
        put(" %d%s[%s]%s", r->fd,
            r->heredoc_strip ? "<<-" : token_names[r->kind], r->word,
            r->heredoc ? "!" : "");
    put("}");
}

/* Lex and parse. The caller frees *root; tokens never outlive this call. */
static enum sh_parse_result run(const char *source, struct sh_node **root,
    size_t *error)
{
    struct sh_tokens tokens = {(struct sh_token *)&tokens, 99};
    enum sh_parse_result result = sh_lex(source, &tokens, error);

    *root = NULL;
    if (result != SH_PARSE_OK) {
        check(!tokens.items && !tokens.count, "failed lex empties output", source);
        return result;
    }
    *root = (struct sh_node *)&tokens;
    result = sh_parse(&tokens, root, error);
    check(result == SH_PARSE_OK || !*root, "failed parse empties output", source);
    sh_tokens_free(&tokens);
    check(!tokens.items && !tokens.count, "token free resets", source);
    return result;
}

/* Tokens as "text@begin-end", separated by spaces. */
static void lexes(const char *source, const char *expected)
{
    struct sh_tokens tokens;
    enum sh_parse_result result = sh_lex(source, &tokens, NULL);

    dump_len = 0;
    dump[0] = '\0';
    for (size_t i = 0; i < tokens.count; i++) {
        const struct sh_token *t = &tokens.items[i];

        check((t->kind == SH_WORD) == (t->text != NULL), "text on words", source);
        put("%s%s@%zu-%zu", i ? " " : "",
            t->text ? t->text : token_names[t->kind], t->begin, t->end);
    }
    check(result == SH_PARSE_OK && strcmp(dump, expected) == 0, "tokens", source);
    if (strcmp(dump, expected) != 0)
        fprintf(stderr, "  want %s\n  got  %s\n", expected, dump);
    sh_tokens_free(&tokens);
    check(live_blocks == 0, "lexer leak", source);
}

/* The whole source is a single word whose text is unchanged. */
static void one_word(const char *source)
{
    struct sh_tokens tokens;
    enum sh_parse_result result = sh_lex(source, &tokens, NULL);

    check(result == SH_PARSE_OK && tokens.count == 2
        && tokens.items[0].kind == SH_WORD
        && strcmp(tokens.items[0].text, source) == 0, "one raw word", source);
    sh_tokens_free(&tokens);
}

static void parses(const char *source, const char *expected)
{
    struct sh_node *root;
    enum sh_parse_result result = run(source, &root, NULL);

    dump_len = 0;
    dump[0] = '\0';
    if (root)
        put_node(root);
    check(result == SH_PARSE_OK && strcmp(dump, expected) == 0, "tree", source);
    if (strcmp(dump, expected) != 0)
        fprintf(stderr, "  want %s\n  got  %s\n", expected, dump);
    sh_node_free(root);
    check(live_blocks == 0, "parser leak", source);
}

static void fails(const char *source, enum sh_parse_result expected, size_t at)
{
    struct sh_node *root;
    size_t error = SIZE_MAX;
    enum sh_parse_result result = run(source, &root, &error);

    check(result == expected, "failure kind", source);
    check(error == at, "error offset", source);
    if (result != expected || error != at)
        fprintf(stderr, "  want %d at %zu, got %d at %zu\n", (int)expected, at,
            (int)result, error);
    sh_node_free(root);
    check(live_blocks == 0, "leak after failure", source);
}

static void test_lexer(void)
{
    lexes("", "END@0-0");
    lexes(" \t", "END@2-2");
    lexes("a  bc", "a@0-1 bc@3-5 END@5-5");
    lexes("a&&b||c|d;e&f\n", "a@0-1 &&@1-3 b@3-4 ||@4-6 c@6-7 |@7-8 d@8-9 "
        ";@9-10 e@10-11 &@11-12 f@12-13 NL@13-14 END@14-14");
    lexes("<a>b>>c<<d<&3>&4", "<@0-1 a@1-2 >@2-3 b@3-4 >>@4-6 c@6-7 <<@7-9 "
        "d@9-10 <&@10-12 3@12-13 >&@13-15 4@15-16 END@16-16");
    lexes("<<-E <<- -E", "<<-@0-3 E@3-4 <<-@5-8 -E@9-11 END@11-11");
    lexes("a #b 'c\nd", "a@0-1 NL@7-8 d@8-9 END@9-9");
    lexes("a#b ;#c", "a#b@0-3 ;@4-5 END@7-7");
    lexes("#a\\\nb", "NL@3-4 b@4-5 END@5-5");
    lexes("''", "''@0-2 END@2-2");

    /* Line continuation vanishes, also inside operators and words. */
    lexes("a\\\nb", "ab@0-4 END@4-4");
    lexes("a \\\n b", "a@0-1 b@5-6 END@6-6");
    lexes("a&\\\n&b", "a@0-1 &&@1-5 b@5-6 END@6-6");
    lexes("\"a\\\nb\"", "\"ab\"@0-6 END@6-6");
    lexes("$\\\n{x y}", "${x y}@0-8 END@8-8");

    one_word("a'b c'\"d;e\"f\\ g\\\\\\'");
    one_word("'a\\\nb'");
    one_word("\"a\\\"b'c\nd\"");
    lexes("(a)", "(@0-1 a@1-2 )@2-3 END@3-3");
    parses("(a)", "(sub {[a]})");
    parses("{ a; }", "(group {[a]})");
    parses("(a; (b))", "(sub (seq {[a]} (sub {[b]})))");
    one_word("$(\\\n# )\necho ok)");
    one_word("$(echo \\\n# )\necho ok)");
    one_word("$(echo word\\\n#suffix)");
    one_word("'$('");
    one_word("\"'\"");
    one_word("${x:-a b}${?}$$$");
    one_word("${x:-'}'}");
    one_word("\"${x:-it's \"a b\"}\"");
    one_word("$(echo \"a)\" ')' \\) (b) $(c d))x");
    one_word("$(a # ) '\nb)");
    one_word("$(a \\\nb#)");
    one_word("$(a \\ #)");
    one_word("\"$(echo \"a b\" 'c\"')\"");
    one_word("$((1 + (2 << 3)))");
    one_word("`a b; \\`c d\\` '`");
    one_word("\"`a \"b c\"`\"");
    one_word("\xc3\xa9\xff\r");
}

static void test_parser(void)
{
    parses("", "");
    parses("\n # x\n\n", "");
    parses("a b", "{[a] [b]}");
    parses("a;", "{[a]}");
    parses("a;b\nc", "(seq (seq {[a]} {[b]}) {[c]})");
    parses("a;\n\nb\n", "(seq {[a]} {[b]})");
    parses("a|b|c", "(pipe (pipe {[a]} {[b]}) {[c]})");
    parses("a||b&&c", "(and (or {[a]} {[b]}) {[c]})");
    parses("a&&b||c", "(or (and {[a]} {[b]}) {[c]})");
    parses("a|b&&c|d;e",
        "(seq (and (pipe {[a]} {[b]}) (pipe {[c]} {[d]})) {[e]})");
    parses("a&", "(async {[a]})");
    parses("a&&b|c&d", "(seq (async (and {[a]} (pipe {[b]} {[c]}))) {[d]})");
    parses("a;b&&c&", "(seq {[a]} (async (and {[b]} {[c]})))");
    parses("a&b&", "(seq (async {[a]}) (async {[b]}))");
    parses("a|\n\nb&&\n#x\nc||\nd", "(or (and (pipe {[a]} {[b]}) {[c]}) {[d]})");
    parses("X=1 a 'b c'", "{[X=1] [a] ['b c']}");

    parses(">a", "{ 1>[a]}");
    parses("a<b>c>>d<<e", "{[a] 0<[b] 1>[c] 1>>[d] 0<<[e]}");
    parses("a>x b 2>&1 <y c", "{[a] [b] [c] 1>[x] 2>&[1] 0<[y]}");
    parses("a<&3 4<&- 5>&\"6\"", "{[a] 0<&[3] 4<&[-] 5>&[\"6\"]}");
    parses("a 2>&1>b", "{[a] 2>&[1] 1>[b]}");
    parses("a<&3<&4>&5", "{[a] 0<&[3] 0<&[4] 1>&[5]}");
    parses("a<<'E F' 3<<\\E", "{[a] 0<<['E F'] 3<<[\\E]}");
    parses("a<<-E 3<<-'F'", "{[a] 0<<-[E] 3<<-['F']}");
    parses("a 2>b", "{[a] 2>[b]}");
    parses("a 2 >b", "{[a] [2] 1>[b]}");
    parses("a2>b", "{[a2] 1>[b]}");
    parses("a '2'>b", "{[a] ['2'] 1>[b]}");
    parses("a \\2>b", "{[a] [\\2] 1>[b]}");
    parses("a 2\\\n>b", "{[a] 2>[b]}");
    parses("a 2\\\n >b", "{[a] [2] 1>[b]}");
    parses("a 010>b", "{[a] 10>[b]}");
    parses("a 2147483647>b", "{[a] 2147483647>[b]}");
    parses("a 2147483648>b", "{[a] [2147483648] 1>[b]}");
    parses("a 2;>b", "(seq {[a] [2]} { 1>[b]})");
}

static void test_failures(void)
{
    static const struct {
        const char *source;
        size_t at;
    } syntax[] = {
        {";", 0}, {"&", 0}, {"|a", 0}, {"&& a", 0}, {"a;;b", 2}, {"a&;b", 2},
        {"a\n;b", 2}, {"a||;b", 3}, {"a|&b", 2}, {"a&&&b", 3}, {"a|||b", 3},
        {"a|\n;", 3}, {">", 1}, {"a >", 3}, {"a >\nb", 3}, {"a > | b", 4},
        {"a <>b", 3}, {"a >|b", 3}, {"a 2>3>b", 4}, {"a <<", 4},
        {"a )", 2}, {"a(", 1}, {"b;c>x;&", 6},
    };
    static const struct {
        const char *source;
        size_t at;
    } incomplete[] = {
        {"a 'b", 2}, {"a \"b\n", 2}, {"a\"$(b", 2}, {"a ${b", 2}, {"$(a (b)", 0},
        {"$(a 'b)", 4}, {"$(a #)", 0}, {"a `b\\`", 2}, {"a `b\\", 2}, {"a\\", 1},
        {"a \\\n", 2}, {"a&\\\n", 2}, {"a|", 2}, {"a&&", 3}, {"a||\n\n", 5},
        {"a;b|c&&#x\n", 10},
    };

    for (size_t i = 0; i < sizeof syntax / sizeof *syntax; i++)
        fails(syntax[i].source, SH_PARSE_SYNTAX, syntax[i].at);
    for (size_t i = 0; i < sizeof incomplete / sizeof *incomplete; i++)
        fails(incomplete[i].source, SH_PARSE_INCOMPLETE, incomplete[i].at);
}

/* Fail every allocation in turn; each must be reported and leave nothing. */
static void test_allocation_failures(void)
{
    static const char *const sources[] = {
        "", "a", "a b 2>c <d && e | f || g & h; >i\nj &",
        "\"${a:-\"$(b `c` '$(' \"${d}\")\"}\"x>\"y z\" abcdefghijklmnopqrstuvwxyz",
        "a b >c | d e >f ;;",
        "$( ( ( ( ( ( ( ( ( ( ( ( ( ( ( ( ( ( a ",
        "a $(b <<c <<-\"d e\" <(f <<g)\n)\nc\n\td e\n) <(h <<i\n)\ni)",
        "a <(b <<c\n)\n",
    };

    for (size_t i = 0; i < sizeof sources / sizeof *sources; i++) {
        enum sh_parse_result normal;
        enum sh_parse_result result;
        struct sh_node *root;
        size_t nth = 0;
        size_t error;
        bool injected;

        normal = run(sources[i], &root, &error);
        sh_node_free(root);
        do {
            fail_at = ++nth;
            result = run(sources[i], &root, &error);
            injected = fail_at == 0;
            fail_at = 0;
            check(result == (injected ? SH_PARSE_NOMEM : normal),
                "allocation failure result", sources[i]);
            sh_node_free(root);
            check(live_blocks == 0, "allocation failure leak", sources[i]);
        } while (injected && nth < 10000);
        check(nth > 1 && !injected, "allocation sweep finished", sources[i]);
    }
}

static void test_free_empty(void)
{
    struct sh_tokens tokens = {NULL, 0};
    struct sh_node *root = (struct sh_node *)&tokens;

    sh_node_free(NULL);
    sh_tokens_free(NULL);
    sh_tokens_free(&tokens);
    check(sh_parse(&tokens, &root, NULL) == SH_PARSE_OK && !root,
        "no tokens parse as empty", "");
}

static char *repeat(const char *unit, size_t count)
{
    size_t size = strlen(unit);
    char *text = malloc(size * count + 1);

    if (!text)
        abort();
    for (size_t i = 0; i < count; i++)
        memcpy(text + i * size, unit, size);
    text[size * count] = '\0';
    return text;
}

/* Neither nesting nor length may consume the C stack. */
static void test_large(void)
{
    static const struct {
        const char *unit;
        enum sh_parse_result result;
    } cases[] = {
        {"a;", SH_PARSE_OK}, {"a|", SH_PARSE_INCOMPLETE}, {"a ", SH_PARSE_OK},
        {"$(", SH_PARSE_INCOMPLETE}, {"\"${a", SH_PARSE_INCOMPLETE},
        {">a ", SH_PARSE_OK},
    };

    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        char *source = repeat(cases[i].unit, 200000);
        struct sh_node *root;

        check(run(source, &root, NULL) == cases[i].result, "large input",
            cases[i].unit);
        sh_node_free(root);
        check(live_blocks == 0, "large input leak", cases[i].unit);
        free(source);
    }
}

/* Arbitrary bytes: no crash or leak, and offsets stay inside the source. */
static void test_random(void)
{
    static const char alphabet[] = "a2 \n;&|<>'\"\\$(){}`#";
    uint32_t seed = 42;

    for (unsigned i = 0; i < 200000; i++) {
        char source[25];
        size_t length = i % sizeof source;
        size_t error = 0;
        struct sh_node *root;

        for (size_t j = 0; j < length; j++) {
            seed = seed * 1664525u + 1013904223u;
            source[j] = alphabet[(seed >> 16) % (sizeof alphabet - 1)];
        }
        source[length] = '\0';
        run(source, &root, &error);
        sh_node_free(root);
        check(error <= length, "random offset", source);
        check(live_blocks == 0, "random leak", source);
    }
}

int main(void)
{
    test_lexer();
    test_parser();
    test_failures();
    test_allocation_failures();
    test_free_empty();
    test_large();
    test_random();
    printf("syntax: %u checks, %u failures\n", checks, failures);
    return failures != 0;
}
