/*
 * Link with src/redir.c, src/expand.c, src/vars.c, src/lexer.c, src/parser.c.
 * Each case runs in its own child and empty directory, under an alarm so that
 * a deadlock is a failure. Children use exit so LeakSanitizer checks them.
 */
#include "redir.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define PROBED_FDS 64
#define CHECK(condition) check((condition), #condition, __LINE__)

static struct sh_state state;
static int report_fd; /* Test diagnostics, out of the way of every case. */
static int failed;

static void check(bool ok, const char *what, int line)
{
    if (ok)
        return;
    failed = 1;
    dprintf(report_fd, "tests/redir.c:%d: %s\n", line, what);
}

static struct sh_node *parse(const char *source)
{
    struct sh_tokens tokens;
    struct sh_node *node = NULL;

    if (sh_lex(source, &tokens, NULL) != SH_PARSE_OK
        || sh_parse(&tokens, &node, NULL) != SH_PARSE_OK || !node) {
        dprintf(report_fd, "bad test source: %s\n", source);
        exit(1);
    }
    sh_tokens_free(&tokens);
    return node;
}

static int apply(const char *source)
{
    struct sh_node *node = parse(source);
    int result = sh_redir_apply(&state, node->redirs);

    sh_node_free(node);
    return result;
}

static int apply_body(const char *source, const char *body, bool expand)
{
    struct sh_node *node = parse(source);
    int result;

    for (struct sh_redir *r = node->redirs; r; r = r->next)
        if (r->kind == SH_HEREDOC) {
            r->heredoc = strdup(body);
            r->heredoc_expand = expand;
        }
    result = sh_redir_apply(&state, node->redirs);
    sh_node_free(node);
    return result;
}

static int apply_heredoc(const char *source, const char *body)
{
    return apply_body(source, body, false);
}

static bool is_open(int fd)
{
    return fcntl(fd, F_GETFD) >= 0;
}

static unsigned long long open_set(void)
{
    unsigned long long set = 0;

    for (int fd = 0; fd < PROBED_FDS; fd++)
        set |= (unsigned long long)is_open(fd) << fd;
    return set;
}

static bool say(int fd, const char *text)
{
    return write(fd, text, strlen(text)) == (ssize_t)strlen(text);
}

static bool reads(int fd, const char *expected)
{
    char buffer[256];
    ssize_t got = read(fd, buffer, sizeof buffer);

    return got == (ssize_t)strlen(expected)
        && memcmp(buffer, expected, (size_t)got) == 0;
}

static bool contains(const char *path, const char *expected)
{
    int fd = open(path, O_RDONLY);
    bool same = fd >= 0 && reads(fd, expected);

    if (fd >= 0)
        close(fd);
    return same;
}

static void create(const char *path, const char *text)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);

    CHECK(fd >= 0 && say(fd, text));
    close(fd);
}

static void test_files(void)
{
    unsigned long long before = open_set();
    struct stat info;

    umask(027);
    create("old", "old text");
    CHECK(apply("a >new 3>old 4>>log 5<old") == 0);
    CHECK(open_set() == (before | 7ull << 3));
    CHECK(say(1, "one") && say(3, "x") && say(4, "l1"));
    CHECK(reads(5, "x"));
    CHECK(contains("new", "one") && contains("old", "x"));
    CHECK(stat("new", &info) == 0 && (info.st_mode & 0777) == 0640);
    CHECK(apply("a 4>>log") == 0 && say(4, "l2") && contains("log", "l1l2"));
    CHECK(apply("a >first >second") == 0 && say(1, "s"));
    CHECK(contains("first", "") && contains("second", "s"));
    CHECK(apply("a") == 0);
}

static void test_order(void)
{
    CHECK(apply("a 3>original >&3 2>&1 >file") == 0);
    CHECK(say(2, "err") && say(1, "out"));
    CHECK(contains("original", "err") && contains("file", "out"));
    CHECK(apply("a >both 2>&1") == 0 && say(1, "1") && say(2, "2"));
    CHECK(contains("both", "12"));
}

static void test_dup_and_close(void)
{
    unsigned long long before = open_set();

    create("in", "data");
    CHECK(apply("a 3<in <&3 3<&-") == 0 && !is_open(3) && reads(0, "data"));
    CHECK(open_set() == before);
    CHECK(apply("a 7>&- 7<&- 99999>&-") == 0);
    CHECK(apply("a 1>&1") == 0 && is_open(1));
    CHECK(apply("a 7>&7") == 1 && !is_open(7));
    CHECK(apply("a 5>f 1>&005") == 0 && say(1, "z") && contains("f", "z"));
    CHECK(apply("a >&- >&5") == 0 && say(1, "y") && contains("f", "zy"));
}

/* With low descriptors closed, open returns targets and their neighbours. */
static void test_closed_standard(void)
{
    create("in", "data");
    CHECK(apply("a <&- >&- >out <in") == 0);
    CHECK(reads(0, "data") && say(1, "o") && contains("out", "o"));
    CHECK(apply("a <&- >&- >out") == 0);
    CHECK(!is_open(0) && say(1, "p") && contains("out", "p"));
    CHECK(apply("a >&-") == 0 && apply_heredoc("a <<E", "body") == 0);
    CHECK(reads(0, "body") && !is_open(1));
}

static void test_errors(void)
{
    static const char *const operands[] = {
        "a >&x", "a >&''", "a >&3-", "a >&--", "a >&-1", "a >&+1", "a >&' 1'",
        "a >&1x", "a >&9", "a >&2147483647", "a >&2147483648",
        "a >&18446744073709551617", "a <&file",
    };
    unsigned long long before = open_set();

    CHECK(apply("a 2>errors") == 0);
    for (size_t i = 0; i < sizeof operands / sizeof *operands; i++) {
        check(apply(operands[i]) == 1, operands[i], __LINE__);
        check(open_set() == before, operands[i], __LINE__);
    }
    CHECK(access("file", F_OK) != 0);
    CHECK(apply("a >made <missing >later") == 1);
    CHECK(access("made", F_OK) == 0 && access("later", F_OK) != 0);
    CHECK(apply("a >.") == 1 && apply("a >no/file") == 1);
    CHECK(apply("a 2>message <missing") == 1);
    CHECK(contains("message", "42sh: missing: No such file or directory\n"));
    CHECK(open_set() == before);
}

static void test_limit(void)
{
    struct rlimit limit;

    CHECK(getrlimit(RLIMIT_NOFILE, &limit) == 0);
    limit.rlim_cur = 40;
    CHECK(setrlimit(RLIMIT_NOFILE, &limit) == 0);
    CHECK(apply("a 39>last") == 0 && say(39, "z") && contains("last", "z"));
    CHECK(apply("a 40>over") == 1 && access("over", F_OK) != 0);
    CHECK(apply("a 2147483647>over") == 1 && access("over", F_OK) != 0);
    CHECK(apply("a 40>&1") == 1 && apply_heredoc("a 40<<E", "x") == 1);
}

static void test_expansion(void)
{
    struct sh_redir broken = {.kind = SH_OUT, .fd = 1};
    char word[] = "'open";
    struct sh_redir_saved *saved;
    unsigned long long before;

    CHECK(sh_var_set(&state, "NAME", "a b", false));
    CHECK(sh_var_set(&state, "FD", "5", false));
    CHECK(sh_var_set(&state, "CLOSE", "-", false));
    CHECK(apply("a 5>$NAME >&${FD} 5>&$CLOSE") == 0);
    CHECK(!is_open(5) && say(1, "x") && contains("a b", "x"));
    CHECK(apply("a >'$NAME'") == 0 && access("$NAME", F_OK) == 0);
    CHECK(apply("a >$UNSET") == 1 && apply("a >&$UNSET") == 1);
    broken.word = word;
    CHECK(sh_redir_apply(&state, &broken) == SH_REDIR_EXPANSION);
    CHECK(apply("a >${FILE:=c d} >&${UNSET:?no}") == SH_REDIR_EXPANSION);
    CHECK(sh_var_find(&state, "FILE") && access("c d", F_OK) == 0);
    CHECK(apply_body("a 5<<E", "${BODY:=text}$BODY", true) == 0 && reads(5, "texttext"));
    CHECK(sh_var_find(&state, "BODY") != NULL);
    CHECK(apply_body("a 5<<E", "${UNSET?}", true) == SH_REDIR_EXPANSION);
    before = open_set();
    CHECK(sh_redir_apply_temporarily(&state, &broken, &saved) == SH_REDIR_EXPANSION && !saved);
    CHECK(open_set() == before);
}

static bool directory_empty(const char *path)
{
    DIR *directory = opendir(path);
    struct dirent *entry;
    size_t count = 0;

    if (!directory)
        return false;
    while ((entry = readdir(directory)) != NULL)
        count += entry->d_name[0] != '.';
    closedir(directory);
    return count == 0;
}

static void test_heredoc(void)
{
    enum { SIZE = 1 << 20 };
    unsigned long long before = open_set();
    char *body = malloc(SIZE + 1);
    char *copy = malloc(SIZE + 1);
    size_t got = 0;
    ssize_t count;

    CHECK(body && copy);
    if (!body || !copy)
        exit(1);
    for (size_t i = 0; i < SIZE; i++)
        body[i] = (char)('a' + i % 23);
    body[SIZE] = '\0';
    CHECK(mkdir("tmp", 0700) == 0 && sh_var_set(&state, "TMPDIR", "tmp", true));
    /* No reader exists yet, so a pipe would block here. */
    CHECK(apply_heredoc("a <<E", body) == 0);
    CHECK(directory_empty("tmp") && open_set() == before);
    while ((count = read(0, copy + got, SIZE + 1 - got)) > 0)
        got += (size_t)count;
    CHECK(got == SIZE && memcmp(body, copy, SIZE) == 0);
    CHECK(write(0, "x", 1) < 0);

    CHECK(apply_heredoc("a 4<<'$X'", "$X 'raw' \\\n") == 0);
    CHECK(reads(4, "$X 'raw' \\\n"));
    CHECK(apply_heredoc("a <<E", "") == 0 && reads(0, ""));
    create("in", "file");
    CHECK(apply_heredoc("a <in <<E", "last") == 0 && reads(0, "last"));
    CHECK(apply_heredoc("a <<E <in", "body") == 0 && reads(0, "file"));
    CHECK(sh_var_set(&state, "TMPDIR", "missing", true));
    CHECK(apply_heredoc("a <<E", "fallback") == 0 && reads(0, "fallback"));
    CHECK(apply("a <<E") == 1);
    free(body);
    free(copy);
}

/* Redirected descriptors must reach the executed command. */
static void test_exec(void)
{
    int status = 1;
    pid_t pid = fork();

    if (pid == 0) {
        if (apply_heredoc("a >out 2>&1 3>three <<E", "from heredoc\n") == 0)
            execl("/bin/sh", "sh", "-c", "cat; echo e >&2; echo t >&3",
                (char *)NULL);
        _exit(1);
    }
    CHECK(pid > 0 && waitpid(pid, &status, 0) == pid && status == 0);
    CHECK(contains("out", "from heredoc\ne\n") && contains("three", "t\n"));
}

static void test_save_restore(void)
{
    struct sh_redir_saved *saved;
    unsigned long long before;
    struct sh_node *node;

    CHECK(apply("a >outer 6>private") == 0);
    CHECK(fcntl(6, F_SETFD, FD_CLOEXEC) == 0);
    before = open_set();

    /* 10 and 11 are where copies would go; 5 starts closed. */
    node = parse("a >x >y 5>z 6>w 10>ten 11>eleven 2>&1 <&-");
    CHECK(sh_redir_apply_temporarily(&state, node->redirs, &saved) == 0 && saved);
    CHECK(!is_open(0) && say(1, "in") && say(2, "ner") && say(10, "10"));
    for (int fd = 12; fd < PROBED_FDS; fd++)
        if (is_open(fd) && fd != report_fd)
            CHECK(fcntl(fd, F_GETFD) & FD_CLOEXEC);
    CHECK(sh_redir_undo(saved) == 0);
    sh_node_free(node);
    CHECK(open_set() == before);
    CHECK(say(1, "outer") && contains("outer", "outer"));
    CHECK(contains("y", "inner") && contains("ten", "10"));
    CHECK(contains("eleven", ""));
    CHECK(fcntl(6, F_GETFD) == FD_CLOEXEC && fcntl(1, F_GETFD) == 0);

    /* Saving 1 after 10 and 11 must not put its copy on either. */
    node = parse("a 10>ten 11>eleven >x");
    CHECK(sh_redir_apply_temporarily(&state, node->redirs, &saved) == 0);
    CHECK(sh_redir_undo(saved) == 0 && open_set() == before);
    sh_node_free(node);
    CHECK(say(1, "+") && contains("outer", "outer+"));

    node = parse("a >x 5>z 2>x <missing");
    CHECK(sh_redir_apply_temporarily(&state, node->redirs, &saved) == 1 && !saved);
    sh_node_free(node);
    CHECK(open_set() == before);
    CHECK(say(1, "!") && contains("outer", "outer+!"));

    CHECK(sh_redir_apply_temporarily(&state, NULL, &saved) == 0 && !saved);
    CHECK(sh_redir_undo(NULL) == 0 && open_set() == before);
}

static int begin(const char *source, struct sh_redir_saved **saved)
{
    struct sh_node *node = parse(source);
    int result = sh_redir_apply_temporarily(&state, node->redirs, saved);

    sh_node_free(node);
    return result;
}

/* Private copies must look closed to operands; real descriptors must not. */
static void test_hidden_copies(void)
{
    static const char *const hidden[] = {
        "a 1>&10", "a <&10", "a 1>&$FD", "a >x 2>y 5>&10", "a >x 2>y 5>&11",
        "a 10>x 1>&11", "a 10>&- 1>&10",
    };
    struct sh_redir_saved *saved;
    unsigned long long before;

    CHECK(apply("a >outer") == 0);
    CHECK(sh_var_set(&state, "FD", "10", false));
    before = open_set();
    CHECK(!is_open(10) && !is_open(11));
    for (size_t i = 0; i < sizeof hidden / sizeof *hidden; i++) {
        int result = begin(hidden[i], &saved);

        check(result == 1 && !saved, hidden[i], __LINE__);
        sh_redir_undo(saved);
        check(open_set() == before, hidden[i], __LINE__);
    }

    /* Opened earlier in the same list. */
    CHECK(begin("a 10>ten 1>&10 11>&$FD 2>&11", &saved) == 0);
    CHECK(say(1, "a") && say(2, "b") && contains("ten", "ab"));
    CHECK(sh_redir_undo(saved) == 0 && open_set() == before);

    /* Open before the list, so the copies go elsewhere. */
    CHECK(apply("a 10>real") == 0);
    CHECK(begin("a 1>&10", &saved) == 0 && say(1, "r"));
    CHECK(sh_redir_undo(saved) == 0 && contains("real", "r"));
    CHECK(apply("a 10>&-") == 0 && open_set() == before);
    CHECK(say(1, "o") && contains("outer", "o"));
}

static bool run_case(const char *name, void (*test)(void))
{
    char directory[64];
    int status = 1;
    pid_t pid;

    snprintf(directory, sizeof directory, "/tmp/42sh-redir-%ld-%.8s",
        (long)getpid(), name);
    if (mkdir(directory, 0700) != 0) {
        perror(directory);
        return false;
    }
    fflush(NULL);
    pid = fork();
    if (pid == 0) {
        char *const empty[] = {NULL};

        alarm(20);
        for (int fd = 3; fd < 40; fd++)
            close(fd);
        if (chdir(directory) != 0 || !sh_state_init(&state, empty))
            _exit(1);
        test();
        sh_state_destroy(&state);
        exit(failed);
    }
    if (pid < 0 || waitpid(pid, &status, 0) != pid)
        status = 1;
    pid = fork();
    if (pid == 0) {
        execlp("rm", "rm", "-rf", directory, (char *)NULL);
        _exit(127);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
    if (status != 0)
        fprintf(stderr, "FAIL %s (wait status %d)\n", name, status);
    return status == 0;
}

int main(void)
{
    static const struct {
        const char *name;
        void (*run)(void);
    } cases[] = {
        {"files", test_files}, {"order", test_order},
        {"dup and close", test_dup_and_close},
        {"closed standard", test_closed_standard}, {"errors", test_errors},
        {"limit", test_limit}, {"expansion", test_expansion},
        {"heredoc", test_heredoc}, {"exec", test_exec},
        {"save and restore", test_save_restore},
        {"hidden copies", test_hidden_copies},
    };
    size_t total = sizeof cases / sizeof *cases;
    size_t passed = 0;

    report_fd = fcntl(STDERR_FILENO, F_DUPFD_CLOEXEC, 30);
    if (report_fd < 0)
        return 1;
    for (size_t i = 0; i < total; i++)
        passed += run_case(cases[i].name, cases[i].run);
    printf("redir: %zu/%zu cases passed\n", passed, total);
    return passed != total;
}
