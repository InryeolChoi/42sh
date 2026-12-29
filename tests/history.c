/*
 * Usage: history DIRECTORY
 *
 * Creates the directory and works only there: HOME points at it, both in the
 * shell state and in the environment. Files are overwritten, never deleted.
 */
#include "sh_history.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <readline/history.h>

static struct sh_state state;
static char root[PATH_MAX];
static char file[PATH_MAX + 32];
static int checks;
static int failures;
static int console;

static void check(bool ok, const char *what, const char *detail)
{
    checks++;
    if (!ok) {
        failures++;
        dprintf(console, "FAIL %s: %s\n", what, detail);
    }
}

static void check_text(const char *actual, const char *expected, const char *what)
{
    bool ok = actual && strcmp(actual, expected) == 0;

    check(ok, what, actual ? actual : "(null)");
    if (!ok)
        dprintf(console, "  expected: %s\n", expected);
}

static void put_file(const char *path, const char *text)
{
    FILE *stream = fopen(path, "w");

    check(stream && fputs(text, stream) >= 0, "create file", path);
    if (stream)
        fclose(stream);
}

static const char *get_file(const char *path)
{
    static char text[65536];
    FILE *stream = fopen(path, "r");
    size_t length = stream ? fread(text, 1, sizeof text - 1, stream) : 0;

    text[length] = '\0';
    if (stream)
        fclose(stream);
    return text;
}

static void set(const char *name, const char *value)
{
    check(sh_var_set(&state, name, value, false), "set variable", name);
}

/* All entries, each followed by a vertical bar. */
static const char *entries(void)
{
    static char text[65536];

    text[0] = '\0';
    for (int i = 0; i < history_length; i++) {
        strcat(text, history_list()[i]->line);
        strcat(text, "|");
    }
    return text;
}

static void start(const char *const *commands)
{
    put_file(file, "");
    set("HISTFILE", file);
    check(sh_history_init(&state), "init", file);
    for (; *commands; commands++)
        sh_history_add(*commands);
}

/* Persistence */

static void test_persistence(void)
{
    static const char *const awkward[] = {
        "echo one\n", "cat <<E\n#1 body\n\\#2 body\n\n#three\nE\n", "#4 comment",
        "\\#5", "printf 'a\n\nb'", "   \n", "", "\n", "tab\there", "back\\\\slash", NULL,
    };
    static const char expected[] = "echo one|cat <<E\n#1 body\n\\#2 body\n\n#three"
        "\nE|#4 comment|\\#5|printf 'a\n\nb'|tab\there|back\\\\slash|";
    char saved[4096];
    struct stat status;

    start(awkward);
    check_text(entries(), expected, "added entries");
    check(sh_history_persist(), "persist", "");
    strcpy(saved, get_file(file));
    check(sh_history_persist(), "persist again", "");
    check_text(get_file(file), saved, "nothing is saved twice");
    sh_history_destroy();
    check(history_length == 0, "destroy", "");
    sh_history_add("ignored");
    check(history_length == 0, "add without a session", "");

    check(sh_history_init(&state), "reload", "");
    check_text(entries(), expected, "round trip");
    sh_history_add("later");
    check(sh_history_persist(), "persist to loaded file", "");
    check(strncmp(get_file(file), saved, strlen(saved)) == 0, "appends", get_file(file));
    check(sh_history_init(&state), "reload", "");
    check(strstr(entries(), "slash|later|") != NULL, "second session", entries());

    /* Another session saved in the meantime. */
    sh_history_add("mine");
    put_file(file, "#1\ntheirs");
    check(sh_history_persist(), "persist after another session", "");
    check(sh_history_init(&state), "reload", "");
    check_text(entries(), "theirs|mine|", "sessions merge, newline repaired");

    put_file(file, "plain one\nplain two\n\n");
    check(sh_history_init(&state), "file without times", "");
    sh_history_add("multi\nline");
    check(sh_history_persist(), "persist to file without times", "");
    check(sh_history_init(&state), "reload", "");
    check_text(entries(), "plain one|plain two|multi\nline|", "mixed file");

    put_file(file, "#1\nbash one\n#2\nbash 'two\nlines'\n#3\n#4\nlast");
    check(sh_history_init(&state), "Bash file", "");
    check_text(entries(), "bash one|bash 'two\nlines'|last|", "Bash file");

    /* The default place, and its mode if it is new. */
    sh_var_unset(&state, "HISTFILE");
    check(sh_history_init(&state), "default file", "");
    sh_history_add("in home");
    check(sh_history_persist(), "persist to default file", "");
    check(stat(".42sh_history", &status) == 0 && (status.st_mode & 0777) == 0600,
        "default file is private", "");
    check(strstr(get_file(".42sh_history"), "in home\n") != NULL, "default file", "");
}

static void test_limits(void)
{
    char name[32];
    char *expanded;

    put_file(file, "a\nb\nc\nd\n");
    set("HISTFILE", file);
    set("HISTSIZE", "3");
    check(sh_history_init(&state), "small history", "");
    check_text(entries(), "b|c|d|", "newest are loaded");
    check(sh_history_expand(NULL, "!3", &expanded) == SH_HISTORY_EXPANDED, "!3", "");
    check_text(expanded, "c", "numbers count dropped entries");
    free(expanded);
    for (int i = 0; i < 5; i++) {
        snprintf(name, sizeof name, "n%d", i);
        sh_history_add(name);
    }
    check_text(entries(), "n2|n3|n4|", "size is kept");
    check(sh_history_persist(), "persist", "");
    check(strstr(get_file(file), "d\n#") && !strstr(get_file(file), "n1"),
        "only entries still there are saved", get_file(file));
    set("HISTSIZE", "0");
    check(sh_history_init(&state), "no history", "");
    sh_history_add("x");
    check(history_length == 0 && sh_history_persist(), "no history", entries());
    set("HISTSIZE", "99999999999999999999");
    check(sh_history_init(&state) && history_length > 3, "huge size", "");
    set("HISTSIZE", "12x");
    check(sh_history_init(&state), "invalid size", "");
    check(history_max_entries == 500, "default size", "");
    sh_var_unset(&state, "HISTSIZE");
    /* /dev/null is a device, not a file: history is kept for the session only. */
    set("HISTFILE", "/dev/null");
    check(sh_history_init(&state), "a character device is not a file", "");
    sh_history_add("not kept");
    check(history_length == 1 && sh_history_persist(), "a character device is not written", "");
    sh_var_unset(&state, "HISTFILE");
}

static void test_bad_files(void)
{
    char path[PATH_MAX + 32];
    struct flock lock = {.l_type = F_WRLCK, .l_whence = SEEK_SET};
    int ends[2];
    int status;
    char byte = 0;
    pid_t pid;
    int fd;

    set("HISTFILE", root);
    check(!sh_history_init(&state), "a directory is refused", "");
    sh_history_add("still works");
    check_text(entries(), "still works|", "history without file");
    check(sh_history_persist(), "nothing to save to", "");

    snprintf(path, sizeof path, "%s/fifo", root);
    check(mkfifo(path, 0600) == 0 || errno == EEXIST, "mkfifo", path);
    set("HISTFILE", path);
    check(!sh_history_init(&state), "a FIFO is refused without blocking", "");

    set("HISTFILE", "missing/file");
    check(sh_history_init(&state), "missing file", "");
    sh_history_add("x");
    check(!sh_history_persist(), "cannot save", "");
    check(!sh_history_persist(), "entries stay unsaved", "");

    set("HISTFILE", "");
    check(sh_history_init(&state), "empty HISTFILE", "");
    sh_history_add("x");
    check(sh_history_persist(), "empty HISTFILE", "");

    /* A forked child must not save the entries of the shell. */
    put_file(file, "");
    set("HISTFILE", file);
    check(sh_history_init(&state), "init", "");
    sh_history_add("once");
    pid = fork();
    if (pid == 0) {
        sh_history_persist();
        _exit(0);
    }
    waitpid(pid, &status, 0);
    check_text(get_file(file), "", "child does not save");

    /* Another process holds the file. */
    check(pipe(ends) == 0, "pipe", "");
    pid = fork();
    if (pid == 0) {
        fd = open(file, O_RDWR);
        fcntl(fd, F_SETLK, &lock);
        if (write(ends[1], &byte, 1) == 1)
            pause();
        _exit(0);
    }
    check(read(ends[0], &byte, 1) == 1, "locked", "");
    check(!sh_history_persist(), "gives up on a locked file", "");
    check_text(get_file(file), "", "locked file is unchanged");
    kill(pid, SIGKILL);
    waitpid(pid, &status, 0);
    close(ends[0]);
    close(ends[1]);
    check(sh_history_persist(), "retry", "");
    check(strstr(get_file(file), "once\n") != NULL, "retry saves", get_file(file));
}

/* Expansion */

static void test_expansion(void)
{
    static const char *const commands[] = {
        "echo first", "ls -l /tmp", "echo second", "make 'a\nb'", "git log", NULL,
    };
    static const struct {
        const char *before;
        const char *line;
        enum sh_history_result result;
        const char *expected;
    } cases[] = {
        {NULL, "!!\n", SH_HISTORY_EXPANDED, "git log\n"},
        {NULL, "!!", SH_HISTORY_EXPANDED, "git log"},
        {NULL, "sudo !! | cat\n", SH_HISTORY_EXPANDED, "sudo git log | cat\n"},
        {NULL, "!! && !!", SH_HISTORY_EXPANDED, "git log && git log"},
        {NULL, "!echo\n", SH_HISTORY_EXPANDED, "echo second\n"},
        {NULL, "!ls;true", SH_HISTORY_EXPANDED, "ls -l /tmp;true"},
        {NULL, "!m", SH_HISTORY_EXPANDED, "make 'a\nb'"},
        {NULL, "!1", SH_HISTORY_EXPANDED, "echo first"},
        {NULL, "!2 x", SH_HISTORY_EXPANDED, "ls -l /tmp x"},
        {NULL, "!-1", SH_HISTORY_EXPANDED, "git log"},
        {NULL, "!-5", SH_HISTORY_EXPANDED, "echo first"},
        {NULL, "echo \"!1\"", SH_HISTORY_EXPANDED, "echo \"echo first\""},
        {NULL, "echo !$", SH_HISTORY_EXPANDED, "echo log"},
        {NULL, "^log^status", SH_HISTORY_EXPANDED, "git status"},
        {NULL, "!2:p\n", SH_HISTORY_PRINT_ONLY, "ls -l /tmp\n"},
        {NULL, "", SH_HISTORY_UNCHANGED, ""},
        {NULL, "\n", SH_HISTORY_UNCHANGED, "\n"},
        {NULL, "plain", SH_HISTORY_UNCHANGED, "plain"},
        {NULL, "echo '!!'", SH_HISTORY_UNCHANGED, "echo '!!'"},
        {NULL, "echo \\!!", SH_HISTORY_UNCHANGED, "echo \\!!"},
        {NULL, "! true", SH_HISTORY_UNCHANGED, "! true"},
        {NULL, "test a != b", SH_HISTORY_UNCHANGED, "test a != b"},
        {NULL, "echo $! ${!} !", SH_HISTORY_UNCHANGED, "echo $! ${!} !"},
        {NULL, "echo [!a]* !(a)", SH_HISTORY_UNCHANGED, "echo [!a]* !(a)"},
        {NULL, "echo a # !!", SH_HISTORY_UNCHANGED, "echo a # !!"},
        {NULL, "echo \"hi!\"", SH_HISTORY_UNCHANGED, "echo \"hi!\""},
        {NULL, "!missing", SH_HISTORY_ERROR, NULL},
        {NULL, "!99", SH_HISTORY_ERROR, NULL},
        {NULL, "!0", SH_HISTORY_ERROR, NULL},
        {NULL, "!-6", SH_HISTORY_ERROR, NULL},
        {NULL, "!99999999999999999999", SH_HISTORY_ERROR, NULL},
        /* Continued commands. */
        {"echo 'a\n", "!!' !1\n", SH_HISTORY_EXPANDED, "!!' echo first\n"},
        {"echo 'a\n", "!!\n", SH_HISTORY_UNCHANGED, "!!\n"},
        {"echo 'a\n", "\n", SH_HISTORY_UNCHANGED, "\n"},
        {"echo \"a'\n", "!1' !1\"\n", SH_HISTORY_EXPANDED, "echo first' echo first\"\n"},
        {"echo \"a\n", "^log^x^\"", SH_HISTORY_UNCHANGED, "^log^x^\""},
        {"echo it\\'s &&\n", "!1\n", SH_HISTORY_EXPANDED, "echo first\n"},
        {"true && # don't\n", "!1\n", SH_HISTORY_EXPANDED, "echo first\n"},
        {"echo a#'\n", "!!\n", SH_HISTORY_UNCHANGED, "!!\n"},
    };
    char *expanded;

    start(commands);
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        enum sh_history_result result = sh_history_expand(cases[i].before,
            cases[i].line, &expanded);

        check(result == cases[i].result, "expansion result", cases[i].line);
        if (cases[i].expected)
            check_text(expanded, cases[i].expected, cases[i].line);
        else
            check(!expanded, "no text after an error", cases[i].line);
        free(expanded);
    }
    check(history_length == 5, "expansion adds nothing", "");
    sh_history_destroy();
    check(sh_history_expand(NULL, "!!", &expanded) == SH_HISTORY_ERROR,
        "empty history", "");
}

/* fc */

static char executed[4096];
static int run_status;
static bool run_nested;
static bool run_exits;

/* Editors really run; commands are only noted. */
static int run(struct sh_state *shell, const char *source)
{
    if (strstr(source, "42sh-fc-")) {
        int status = system(source);

        return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
    }
    strcat(executed, source);
    strcat(executed, "|");
    if (run_nested) {
        char *again[] = {"fc", "-s", "loop", NULL};

        return sh_history_fc(shell, again, run);
    }
    shell->exit_requested = run_exits;
    return run_status;
}

static char output[4096];
static char errors[4096];

static int redirect(int fd, const char *path)
{
    int saved = dup(fd);
    int target = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);

    dup2(target, fd);
    close(target);
    return saved;
}

static int fc(const char *const *arguments)
{
    char *argv[8] = {"fc"};
    int out = redirect(STDOUT_FILENO, "out");
    int err = redirect(STDERR_FILENO, "err");
    int status;

    for (int i = 0; arguments[i]; i++)
        argv[i + 1] = (char *)arguments[i];
    executed[0] = '\0';
    status = sh_history_fc(&state, argv, run);
    dup2(out, STDOUT_FILENO);
    dup2(err, STDERR_FILENO);
    close(out);
    close(err);
    strcpy(output, get_file("out"));
    strcpy(errors, get_file("err"));
    return status;
}

#define FC(...) fc((const char *const[]){__VA_ARGS__, NULL})

static const char *const five[] = {
    "echo one", "ls", "echo two\nmore", "pwd", "a=b", "fc", NULL,
};

static void test_fc_list(void)
{
    static const struct {
        const char *arguments[6];
        const char *expected;
    } cases[] = {
        {{"-l"}, "1\techo one\n2\tls\n3\techo two\n\tmore\n4\tpwd\n5\ta=b\n"},
        {{"-ln", "1", "2"}, "\techo one\n\tls\n"},
        {{"-l", "-n", "-r", "1", "2"}, "\tls\n\techo one\n"},
        {{"-lr", "1", "2"}, "2\tls\n1\techo one\n"},
        {{"-l", "2", "1"}, "2\tls\n1\techo one\n"},
        {{"-lr", "2", "1"}, "1\techo one\n2\tls\n"},
        {{"-l", "4"}, "4\tpwd\n5\ta=b\n"},
        {{"-l", "-2"}, "4\tpwd\n5\ta=b\n"},
        {{"-l", "-3", "-2"}, "3\techo two\n\tmore\n4\tpwd\n"},
        {{"-l", "--", "-1"}, "5\ta=b\n"},
        {{"-l", "+2", "+2"}, "2\tls\n"},
        {{"-l", "echo", "pw"}, "3\techo two\n\tmore\n4\tpwd\n"},
        {{"-l", "a=", "a="}, "5\ta=b\n"},
        {{"-l", "0", "1"}, "1\techo one\n"},
        {{"-l", "4", "99"}, "4\tpwd\n5\ta=b\n"},
        {{"-l", "-99", "1"}, "1\techo one\n"},
        {{"-l", "-99999999999999999999", "99999999999999999999"},
            "1\techo one\n2\tls\n3\techo two\n\tmore\n4\tpwd\n5\ta=b\n"},
    };
    static const char *const wrong[][5] = {
        {"-x"}, {"-ls"}, {"-sr"}, {"-s", "-n"}, {"-n"}, {"-l", "-e", "vi"},
        {"-e"}, {"-l", "1", "2", "3"}, {"-s", "a=b", "1", "2"}, {"-s", "1", "2"},
        {"1", "2", "3"},
    };
    static const char *const twenty[] = {
        "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12", "13",
        "14", "15", "16", "17", "18", "19", "20", "fc -l", NULL,
    };

    start(five);
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        check(fc(cases[i].arguments) == 0, "fc status", cases[i].arguments[1]
            ? cases[i].arguments[1] : cases[i].arguments[0]);
        check_text(output, cases[i].expected, "fc -l");
        check_text(errors, "", "fc -l errors");
    }
    for (size_t i = 0; i < sizeof wrong / sizeof *wrong; i++) {
        check(fc(wrong[i]) == 2, "wrong usage", wrong[i][0]);
        check(strstr(errors, "usage: fc") && !*output && !*executed, "usage", errors);
    }
    check(FC("-l", "nothing") == 1 && *errors, "fc -l with unknown command", errors);
    check(history_length == 6, "listing keeps the fc command", entries());
    start(twenty);
    check(FC("-l") == 0, "default range", "");
    check(strncmp(output, "5\t5\n", 4) == 0 && strstr(output, "20\t20\n"),
        "default range", output);
    start(five + 6);
    check(FC("-l") == 0 && !*output, "empty list", output);
    check(FC("-s") == 1 && FC("-e", "true") == 1, "empty history", "");
}

static void test_fc_again(void)
{
    static const char *const loop[] = {"loop x", "loop y", "loop z", NULL};
    static const struct {
        const char *arguments[4];
        const char *expected;
    } cases[] = {
        {{"-s"}, "a=b"},
        {{"-s", "ls"}, "ls"},
        {{"-s", "1"}, "echo one"},
        {{"-s", "-4"}, "ls"},
        {{"-s", "one=1", "1"}, "echo 1"},
        {{"-s", "o=0", "3"}, "ech0 two\nmore"},
        {{"-s", "o t=", "echo"}, "echwo\nmore"},
        {{"-s", "o=a=b", "1"}, "echa=b one"},
        {{"-s", "none=x", "pwd"}, "pwd"},
        {{"-s", "=x"}, "a=b"},
    };
    char expected[256];

    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        start(five);
        run_status = (int)i;
        if (strcmp(cases[i].arguments[1] ? cases[i].arguments[1] : "", "=x") == 0) {
            check(fc(cases[i].arguments) == 1 && !*executed, "empty pattern", executed);
            continue;
        }
        check(fc(cases[i].arguments) == (int)i, "status of the command", "");
        snprintf(expected, sizeof expected, "%s|", cases[i].expected);
        check_text(executed, expected, "fc -s");
        snprintf(expected, sizeof expected, "%s\n", cases[i].expected);
        check_text(errors, expected, "command is shown");
        check(history_length == 6, "fc is replaced", entries());
        check_text(history_list()[5]->line, cases[i].expected, "fc is replaced");
        check(sh_history_persist() && !strstr(get_file(file), "\nfc\n"),
            "fc is not saved", get_file(file));
    }
    run_status = 0;
    start(five);
    check(FC("-s", "6") == 1 && FC("-s", "0") == 1 && FC("-s", "-6") == 1
        && FC("-s", "nothing") == 1 && FC("-s", "-0") == 1 && !*executed,
        "outside of the history", executed);
    check(history_length == 6, "a failed fc stays", entries());

    run_exits = true;
    check(FC("-s", "ls") == 0 && state.exit_requested, "exit", "");
    run_exits = false;
    state.exit_requested = false;

    /* Not recorded, as in a script: the last entry is then a candidate. */
    start(loop);
    sh_history_add("");
    check(FC("-s") == 0, "fc not in the history", "");
    check_text(executed, "loop z|", "fc not in the history");

    start(loop);
    run_nested = true;
    check(FC("-s", "loop") == 1 && strstr(errors, "nested"), "endless fc", errors);
    run_nested = false;
    check(FC("-s", "loop") == 0, "nesting is undone", errors);
}

static int count_files(const char *directory)
{
    DIR *stream = opendir(directory);
    int count = 0;

    while (stream && readdir(stream))
        count++;
    if (stream)
        closedir(stream);
    return count - 2;
}

static void test_fc_edit(void)
{
    static const char look[] = "sh -c 'cat \"$1\" >shown; cp edited \"$1\"' sh";
    static const char *const replace =
        "sh -c 'cp edited \"it'\\''s tmp/new\"; mv \"it'\\''s tmp/new\" \"$1\"' sh";

    check(mkdir("it's tmp", 0700) == 0 || errno == EEXIST, "mkdir", "");
    set("TMPDIR", "it's tmp");
    put_file("edited", "new command\nand another\n");

    start(five);
    run_status = 7;
    check(FC("-e", look, "2", "3") == 7, "status after editing", errors);
    check_text(get_file("shown"), "ls\necho two\nmore\n", "text to edit");
    check_text(executed, "new command\nand another\n|", "edited commands run");
    check_text(errors, "new command\nand another\n", "edited commands are shown");
    check_text(history_list()[5]->line, "new command\nand another", "history");
    run_status = 0;

    start(five);
    check(FC("-r", "-e", look, "1", "2") == 0, "edit in reverse", errors);
    check_text(get_file("shown"), "ls\necho one\n", "edit in reverse");
    start(five);
    set("FCEDIT", look);
    check(FC("--") == 0, "FCEDIT", errors);
    check_text(get_file("shown"), "a=b\n", "the previous command by default");
    start(five);
    check(FC("ls") == 0, "one command", errors);
    check_text(get_file("shown"), "ls\n", "one command");
    start(five);
    check(FC("-e", replace) == 0, "editor that replaces the file", errors);
    check_text(executed, "new command\nand another\n|", "replaced file");

    start(five);
    check(FC("-e", "false") == 1 && !*executed, "editor failure", executed);
    check(history_length == 6, "fc stays after failure", entries());
    check(FC("-e", "true", "77") == 1 && !*executed, "outside of the history", "");
    check(FC("-e", "rm") == 1 && !*executed, "file is gone", executed);
    put_file("edited", " \n\n");
    check(FC("-e", look) == 0 && !*executed, "nothing left to run", executed);
    check(history_length == 5, "nothing is recorded", entries());
    set("TMPDIR", "missing");
    check(FC("-e", "true") == 1 && *errors && !*executed, "no temporary file", errors);
    check(count_files("it's tmp") == 0, "temporary files are removed", "");
}

int main(int argc, char **argv)
{
    if (argc != 2 || (mkdir(argv[1], 0700) < 0 && errno != EEXIST)
        || chdir(argv[1]) < 0 || !getcwd(root, sizeof root)
        || setenv("HOME", root, 1) < 0) {
        printf("usage: %s DIRECTORY\n", argv[0]);
        return 2;
    }
    console = dup(STDOUT_FILENO);
    snprintf(file, sizeof file, "%s/history", root);
    if (console < 0 || !freopen("diagnostics", "w", stderr)
        || setvbuf(stderr, NULL, _IONBF, 0) != 0)
        return 2;
    set("HOME", root);
    test_persistence();
    test_limits();
    test_bad_files();
    test_expansion();
    test_fc_list();
    test_fc_again();
    test_fc_edit();
    sh_history_destroy();
    sh_state_destroy(&state);
    dprintf(console, "history: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
