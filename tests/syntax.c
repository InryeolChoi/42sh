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
    ">|", "<>", "END", "(", ")", ";;", ";&"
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

static void put_node(const struct sh_node *node);

/* What only compounds and functions have: words before the list, or no list. */
static void put_compound(const struct sh_node *node, const char *name)
{
    put("(%s ", name);
    for (size_t i = 0; i < node->word_count; i++)
        put("[%s] ", node->words[i]);
    if (node->left)
        put_node(node->left);
    else
        put("-");
    if (node->right) {
        put(" ");
        put_node(node->right);
    }
    for (const struct sh_redir *r = node->redirs; r; r = r->next)
        put(" %d%s[%s]", r->fd, token_names[r->kind], r->word);
    put(")");
}

static void put_node(const struct sh_node *node)
{
    static const char *const names[] = {"", "seq", "async", "and", "or", "pipe", "sub", "group",
        "not", "if", "while", "until", "for", "case", "function", "parts", "item"};

    if (node->kind != SH_COMMAND) {
        put_compound(node, names[node->kind]);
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
    lexes("<>a>|b", "<>@0-2 a@2-3 >|@3-5 b@5-6 END@6-6");
    lexes("<\\\n>a>\\\n|b", "<>@0-4 a@4-5 >|@5-9 b@9-10 END@10-10");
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
    parses("a<>b>|c 3<>d", "{[a] 0<>[b] 1>|[c] 3<>[d]}");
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
        {";", 0}, {"&", 0}, {"|a", 0}, {"&& a", 0}, {"a;;b", 1}, {"a&;b", 2},
        {"a\n;b", 2}, {"a||;b", 3}, {"a|&b", 2}, {"a&&&b", 3}, {"a|||b", 3},
        {"a|\n;", 3}, {">", 1}, {"a >", 3}, {"a >\nb", 3}, {"a > | b", 4},
        {"a <>", 4}, {"a >|", 4}, {"a > |b", 4}, {"a ><b", 3}, {"a 2>3>b", 4}, {"a <<", 4},
        {"a )", 2}, {"a(b", 2}, {"b;c>x;&", 5}, {"a;& b", 1},
    };
    static const struct {
        const char *source;
        size_t at;
    } incomplete[] = {
        {"a 'b", 2}, {"a \"b\n", 2}, {"a\"$(b", 2}, {"a ${b", 2}, {"$(a (b)", 0},
        {"$(a 'b)", 4}, {"$(a #)", 0}, {"a `b\\`", 2}, {"a `b\\", 2}, {"a\\", 1},
        {"a \\\n", 2}, {"a&\\\n", 2}, {"a|", 2}, {"a&&", 3}, {"a||\n\n", 5},
        {"a;b|c&&#x\n", 10}, {"a(", 2}, {"a $'b\\'", 2}, {"a $(b $'c\\')", 6},
    };

    for (size_t i = 0; i < sizeof syntax / sizeof *syntax; i++)
        fails(syntax[i].source, SH_PARSE_SYNTAX, syntax[i].at);
    for (size_t i = 0; i < sizeof incomplete / sizeof *incomplete; i++)
        fails(incomplete[i].source, SH_PARSE_INCOMPLETE, incomplete[i].at);
}

static void test_compounds(void)
{
    static const char *const syntax[] = {
        "then", "fi", "do a", "done", "esac", "}", "a; }", "if a; fi", "if a; then fi",
        "if a; then b; else fi", "if a then b; fi", "if ; then a; fi", "while a; do done",
        "while do a; done", "for\n", "for 1 in a; do b; done", "for a-b in c; do d; done",
        "for a in b do c; done;)", "for a; in b; do c; done", "for a in b; c", "case a b",
        "case a in b c) d;; esac", "case a in b) c;; ;; esac", "case a in |b) c;; esac",
        "if a; then b; fi c", "{ if a; then b; fi c; }", "{ a }; )", "a() b", "a-b() { c; }",
        "a(b) { c; }", "'a'() { b; }", "f() { }", "! ! a", "a | ! b", "!; a", "a;; b",
        "while a; do b; done done", "if a; then b; done", "(a; fi)", "x=1 { a; })",
    };
    static const char *const incomplete[] = {
        "if", "if a", "if a; then", "if a; then b", "if a; then b; else", "if a; then b; elif c",
        "while a", "until a; do b", "for", "for a", "for a in", "for a in b", "for a in b; do c",
        "case", "case a", "case a in", "case a in b", "case a in b)", "case a in b) c;;",
        "f()", "f(", "f() {", "f() { a", "!", "{ a }", "if a; then b fi", "if 'a",
        "x $(case a in b) c", "x $(case a in b) c;;)",
    };
    char deep[1024];
    struct sh_node *root;

    parses("if a; then b; fi", "(if (parts {[a]} (parts {[b]})))");
    parses("if a\nthen\nb\nelse c; fi >d", "(if (parts {[a]} (parts {[b]} {[c]})) 1>[d])");
    parses("if a; then b; elif c; then d; else e; fi",
        "(if (parts {[a]} (parts {[b]} (if (parts {[c]} (parts {[d]} {[e]}))))))");
    parses("while a; b; do c; done 2>&1",
        "(while (parts (seq {[a]} {[b]}) {[c]}) 2>&[1])");
    parses("until a; do b & done", "(until (parts {[a]} (async {[b]})))");
    parses("for i in a b; do c; done", "(for [i] [a] [b] {[c]})");
    parses("for i in; do c; done", "(for [i] {[c]})");
    parses("for i\nin a\n\ndo c; done", "(for [i] [a] {[c]})");
    parses("for i do c; done; for i; do c; done; for i\ndo c; done",
        "(seq (seq (for [i] [\"$@\"] {[c]}) (for [i] [\"$@\"] {[c]})) (for [i] [\"$@\"] {[c]}))");
    parses("for in in in; do in; done", "(for [in] [in] {[in]})");
    parses("case a in esac", "(case [a] -)");
    parses("case a in b) c;; (d|e) ;; f)\nesac",
        "(case [a] (item [b] {[c]} (item [d] [e] - (item [f] -))))");
    parses("case a\nin\n\nb) c\n;;\n\nesac | d", "(pipe (case [a] (item [b] {[c]})) {[d]})");
    parses("case in in in) in;; if) if a; then b; fi esac",
        "(case [in] (item [in] {[in]} (item [if] (if (parts {[a]} (parts {[b]}))))))");
    parses("f() { a; } >b; c", "(seq (function [f] (group {[a]} 1>[b])) {[c]})");
    parses("f ( )\n\n( a ) && g", "(and (function [f] (sub {[a]})) {[g]})");
    parses("f() for i in a; do b; done", "(function [f] (for [i] [a] {[b]}))");
    parses("case a in b) c;& d) ;& esac", "(case [a] (item [b] {[c]} (item [d] -)))");
    parses("a $'b\\' c'd \"$'e\"", "{[a] [$'b\\' c'd] [\"$'e\"]}");
    parses("x $(case a in b) c;& (d) e; esac) $(echo $')\\'') f",
        "{[x] [$(case a in b) c;& (d) e; esac)] [$(echo $')\\'')] [f]}");
    parses("! a | b && ! c", "(and (not (pipe {[a]} {[b]})) (not {[c]}))");
    parses("! { a; }", "(not (group {[a]}))");
    parses("{ if a; then b; fi }", "(group (if (parts {[a]} (parts {[b]}))))");
    parses("if (a) then { b; } fi", "(if (parts (sub {[a]}) (parts (group {[b]}))))");
    parses("a if then; 'if' b; \\if; b ! }", "(seq (seq (seq {[a] [if] [then]} {['if'] [b]})"
        " {[\\if]}) {[b] [!] [}]})");
    parses("a >if then; >if a", "(seq {[a] [then] 1>[if]} {[a] 1>[if]})");
    parses("x $(case a in b) c;; (d) e;; esac) f", "{[x] [$(case a in b) c;; (d) e;; esac)] [f]}");
    parses("x $(if case a in b) c;; esac then d; fi)y",
        "{[x] [$(if case a in b) c;; esac then d; fi)y]}");
    parses("x \"$(for case in a; do case $case in a|b) c;; esac; done)\" d",
        "{[x] [\"$(for case in a; do case $case in a|b) c;; esac; done)\"] [d]}");
    parses("x $(echo case a in) $(>case in) $(a 2>&1 | case b in b) c; esac)",
        "{[x] [$(echo case a in)] [$(>case in)] [$(a 2>&1 | case b in b) c; esac)]}");
    parses("x $(f() { case a in b) c;; esac; }; f) <(case a in b) (c);; esac)",
        "{[x] [$(f() { case a in b) c;; esac; }; f)] [<(case a in b) (c);; esac)]}");
    parses("x $(case a in # b)\nc) d; esac # )\n)", "{[x] [$(case a in # b)\nc) d; esac # )\n)]}");

    for (size_t i = 0; i < sizeof syntax / sizeof *syntax; i++) {
        size_t error;

        check(run(syntax[i], &root, &error) == SH_PARSE_SYNTAX, "no syntax error", syntax[i]);
        sh_node_free(root);
    }
    for (size_t i = 0; i < sizeof incomplete / sizeof *incomplete; i++) {
        size_t error;

        check(run(incomplete[i], &root, &error) == SH_PARSE_INCOMPLETE, "not incomplete",
            incomplete[i]);
        sh_node_free(root);
    }
    /* Nesting has a limit, which comes before that of the C stack. */
    deep[0] = '\0';
    for (size_t i = 0; i < 200; i++)
        strcat(deep, "if ");
    check(run(deep, &root, &(size_t){0}) == SH_PARSE_SYNTAX, "nesting limit", "if if ...");
    sh_node_free(root);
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
        "if a; then b; elif c; then d; else e; fi >f; while g; do h; done",
        "for i in a b; do case $i in a|b) c;; (d) esac; done; for j; do k; done",
        "f() { g() { a; }; ! b; } 2>c; x $(case a in b) c;; esac)", "if a; then b; elif c",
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
    test_compounds();
    test_allocation_failures();
    test_free_empty();
    test_large();
    test_random();
    printf("syntax: %u checks, %u failures\n", checks, failures);
    return failures != 0;
}
