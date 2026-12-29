#include "procsub.h"
#include "alias.h"
#include "function.h"
#include "jobs.h"
#include "position.h"
#include "redir.h"
#include "trap.h"
#include "quote.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/* Above the descriptors that scripts usually name. */
#define PROCSUB_FD_MIN 10

/* One descriptor kept open for a command, with the child that fills it. */
struct entry {
    int fd;
    int home; /* The number in the path; fd differs while it is moved. */
    pid_t child;
    char *path;
    bool output; /* True for >(list), false for <(list). */
    struct sh_procsub_scope *scope;
    struct entry *next;
};

static struct sh_procsub_scope *current;
static struct entry *entries;

/* Children that have not ended yet. */
static pid_t *waiting;
static size_t waiting_count;
static size_t waiting_capacity;
static sigset_t saved_mask;

/* Does the command redirect this descriptor? */
static bool reserved(const struct sh_redir *redirs, int fd)
{
    for (; redirs; redirs = redirs->next) {
        if (redirs->fd == fd)
            return true;
    }
    return false;
}

/*
 * A copy of the descriptor above the usual ones and away from those the
 * command redirects. The copy has no close-on-exec flag, so the command
 * inherits it and can open the path.
 */
static int reserve_fd(int end, const struct sh_redir *redirs)
{
    int fd = fcntl(end, F_DUPFD, PROCSUB_FD_MIN);

    while (fd >= 0 && reserved(redirs, fd)) {
        int next = fd + 1;

        close(fd);
        fd = fcntl(end, F_DUPFD, next);
    }
    return fd;
}

/* A pipe whose ends are all above the standard descriptors. */
static bool make_pipe(int ends[2])
{
    if (pipe(ends) != 0)
        return false;
    for (size_t i = 0; i < 2; i++) {
        if (ends[i] < 3) {
            int copy = fcntl(ends[i], F_DUPFD_CLOEXEC, 3);

            if (copy < 0) {
                int error = errno;

                close(ends[0]);
                close(ends[1]);
                errno = error;
                return false;
            }
            close(ends[i]);
            ends[i] = copy;
        }
    }
    return true;
}

/* The child of a substitution gets the default signals, not the shell's. */
static void reset_signals(void)
{
    static const int signals[] = {SIGINT, SIGQUIT, SIGTSTP, SIGTTIN, SIGTTOU,
        SIGPIPE, SIGCHLD};
    struct sigaction standard = {.sa_handler = SIG_DFL};

    sigemptyset(&standard.sa_mask);
    for (size_t i = 0; i < sizeof signals / sizeof *signals; i++)
        sigaction(signals[i], &standard, NULL);
}

/*
 * The child that runs the list. It holds one end of the pipe and nothing
 * else: the descriptors of other substitutions are closed, so that no child
 * keeps a pipe open and the reader sees the end of the file.
 */
static void run_list(const struct sh_state *state, const char *list,
    int ends[2], bool output, const sigset_t *before)
{
    struct sh_state copy = *state;
    struct sh_jobs jobs;

    /* The children of the shell are not the children of this one. */
    waiting_count = 0;
    for (struct entry *entry = entries; entry; entry = entry->next)
        close(entry->fd);
    entries = NULL;
    current = NULL;
    if (output) {
        if (dup2(ends[0], STDIN_FILENO) < 0)
            _exit(1);
    } else {
        if (dup2(ends[1], STDOUT_FILENO) < 0)
            _exit(1);
    }
    close(ends[0]);
    close(ends[1]);
    reset_signals();
    sigprocmask(SIG_SETMASK, before, NULL);
    if (state->interactive)
        signal(SIGTERM, SIG_DFL);
    sh_trap_enter_child(&copy);
    sh_redir_enter_child();
    /* The list waits for its own children only. */
    sh_jobs_inherit(&jobs, state->jobs, NULL);
    copy.jobs = &jobs;
    copy.interactive = false;
    copy.exec_in_place = false;
    copy.exit_requested = false;
    copy.echoed = true;
    if (!sh_eval_text(&copy, list))
        copy.last_status = 0;
    copy.last_status = sh_trap_finish(&copy, copy.last_status);
    if (fflush(NULL) == EOF && copy.last_status == 0)
        copy.last_status = 1;
    _exit(copy.last_status);
}

/* Where the paths of the descriptors live. */
static const char *fd_directory(void)
{
    static const char *directory;

    if (!directory)
        directory = access("/dev/fd", F_OK) == 0 ? "/dev/fd" : "/proc/self/fd";
    return directory;
}

static char *descriptor_path(int fd)
{
    const char *directory = fd_directory();
    size_t size = strlen(directory) + 32;
    char *path = malloc(size);

    if (!path)
        return NULL;
    snprintf(path, size, "%s/%d", directory, fd);
    return path;
}

/* Keep the handler out while the list of children changes. */
static void block_chld(void)
{
    sigset_t set;

    sigemptyset(&set);
    sigaddset(&set, SIGCHLD);
    sigprocmask(SIG_BLOCK, &set, &saved_mask);
}

static void unblock_chld(void)
{
    sigprocmask(SIG_SETMASK, &saved_mask, NULL);
}

/*
 * The children of a substitution are not jobs, but they must not stay behind
 * as zombies either. The handler collects them as they end; it waits only
 * for the children of a substitution, never for those of a job.
 */
static void on_sigchld(int signal)
{
    size_t kept = 0;
    int error = errno;

    (void)signal;
    for (size_t i = 0; i < waiting_count; i++) {
        if (waitpid(waiting[i], NULL, WNOHANG) == 0)
            waiting[kept++] = waiting[i];
    }
    waiting_count = kept;
    errno = error;
}

static void install_handler(void)
{
    struct sigaction action = {.sa_handler = on_sigchld};

    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART;
    sigaction(SIGCHLD, &action, NULL);
}

/* Keep a child for later, so that it does not become a zombie. */
static bool remember(pid_t child)
{
    bool ok = true;

    install_handler();
    block_chld();
    if (waiting_count == waiting_capacity) {
        size_t wanted = waiting_capacity ? waiting_capacity * 2 : 16;
        pid_t *grown;

        if (wanted > SIZE_MAX / sizeof(*grown)) {
            ok = false;
        } else {
            grown = realloc(waiting, wanted * sizeof(*grown));
            if (!grown) {
                ok = false;
            } else {
                waiting = grown;
                waiting_capacity = wanted;
            }
        }
    }
    /* It may have ended before the signal was blocked. */
    if (ok && waitpid(child, NULL, WNOHANG) == 0)
        waiting[waiting_count++] = child;
    unblock_chld();
    return ok;
}

/* Collect the children that have ended. */
static void reap(void)
{
    size_t kept = 0;

    block_chld();
    for (size_t i = 0; i < waiting_count; i++) {
        pid_t result = waitpid(waiting[i], NULL, WNOHANG);

        if (result == 0)
            waiting[kept++] = waiting[i];
    }
    waiting_count = kept;
    unblock_chld();
}

static void free_entry(struct entry *entry)
{
    close(entry->fd);
    free(entry->path);
    free(entry);
}

static bool name_character(char c)
{
    return c == '_' || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z')
        || (c >= 'A' && c <= 'Z');
}

/* The end of the name when text starts with it and not with a longer one. */
static const char *skip_name(const char *text, const char *name)
{
    size_t length = strlen(name);

    if (strncmp(text, name, length) != 0 || name_character(text[length]))
        return NULL;
    return text + length;
}

/* Is there a $name or ${name in the text? Quotes are not looked at. */
static bool expands(const char *text, const char *name)
{
    while ((text = strchr(text, '$'))) {
        text++;
        if (*text == '{')
            text++;
        if (*text == '#')
            text++;
        if (skip_name(text, name))
            return true;
    }
    return false;
}

/* Is the name anywhere, not as a part of a longer one? */
static bool mentions(const char *text, const char *name)
{
    for (const char *at = text; (at = strstr(at, name)); at++) {
        if ((at == text || !name_character(at[-1])) && skip_name(at, name))
            return true;
    }
    return false;
}

/* The text without the characters that quote. Null means there is no memory. */
static char *strip_quotes(const char *text)
{
    char *stripped = malloc(strlen(text) + 1);
    size_t length = 0;

    if (!stripped)
        return NULL;
    for (; *text; text++) {
        if (!strchr("'\"\\", *text))
            stripped[length++] = *text;
    }
    stripped[length] = '\0';
    return stripped;
}

/*
 * For text whose quotes cannot be followed with certainty. An expansion in it
 * can give anything, also the command export. When in doubt the answer is yes:
 * a descriptor too many only delays an end of file, as in Bash, but one too few
 * breaks a command.
 */
static bool may_refer(const char *text, const char *name)
{
    char *stripped;
    bool result;

    if (strpbrk(text, "$`"))
        return true;
    stripped = strip_quotes(text);
    result = !stripped || mentions(stripped, name);
    free(stripped);
    return result;
}

static bool refers(const char *source, const char *name);

/* The same for the source of a nested command substitution. */
static bool refers_part(const char *begin, const char *end, const char *name)
{
    char *part = strndup(begin, (size_t)(end - begin));
    bool result = !part || refers(part, name);

    free(part);
    return result;
}

/* Does expanding this word read the variable? */
static bool word_refers(const char *text, const char *name)
{
    bool quoted = false;

    while (*text) {
        if (*text == '\\' && text[1]) {
            text += 2;
        } else if (text[0] == '$' && text[1] == '\'' && !quoted) {
            text = sh_dollar_quote_end(text + 2);
            if (!text)
                return true;
        } else if (*text == '\'' && !quoted) {
            text = strchr(text + 1, '\'');
            if (!text)
                return true;
            text++;
        } else if (text[0] == '$' && text[1] == '(' && text[2] != '(') {
            const char *end = sh_substitution_end(text);

            if (!end || refers_part(text + 2, end - 1, name))
                return true;
            text = end;
        } else if (*text == '`') {
            return may_refer(text, name);
        } else if (text[0] == '$' && (text[1] == '{' || text[1] == '(')) {
            /* The rest has quoting rules of its own. */
            return expands(text, name) || strchr(text, '`')
                || strstr(text + (text[1] == '(' ? 3 : 2), "$(");
        } else if (*text == '$' && skip_name(text + 1, name)) {
            return true;
        } else {
            if (*text == '"')
                quoted = !quoted;
            text++;
        }
    }
    return false;
}

/* Does this argument of export name the variable, or may it after expansion? */
static bool exports(const char *text, const char *name)
{
    size_t length = strcspn(text, "=$`");
    char *stripped;
    bool result;

    if (text[length] == '$' || text[length] == '`')
        return true;
    stripped = strip_quotes(text);
    result = !stripped || mentions(stripped, name);
    free(stripped);
    return result;
}

static bool is_assignment(const char *text)
{
    const char *equals = text;

    while (name_character(*equals))
        equals++;
    return equals > text && *equals == '=';
}

/* What the word is once it is expanded cannot be told without doing it. */
static bool is_dynamic(const char *text)
{
    const char *bracket = strchr(text, '[');

    return strpbrk(text, "$`*?") || (bracket && strchr(bracket, ']'));
}

static bool is_export(const char *text)
{
    char *stripped = strip_quotes(text);
    bool result = !stripped || strcmp(stripped, "export") == 0;

    free(stripped);
    return result;
}

static bool is_redirection(enum sh_token_kind kind)
{
    return kind == SH_IN || kind == SH_OUT || kind == SH_APPEND
        || kind == SH_DUP_IN || kind == SH_DUP_OUT
        || kind == SH_CLOBBER || kind == SH_READ_WRITE;
}

/* The 7 of 7>file: digits with the operator right behind them, as the parser
   has it. The command is still to come. */
static bool is_io_number(const struct sh_tokens *tokens, size_t i)
{
    const struct sh_token *token = &tokens->items[i];

    return i + 1 < tokens->count && token->end == token[1].begin
        && (is_redirection(token[1].kind) || token[1].kind == SH_HEREDOC
            || token[1].kind == SH_HEREDOC_STRIP)
        && *token->text && !token->text[strspn(token->text, "0123456789")];
}

/* Does the source read the variable or export it? */
static bool refers(const char *source, const char *name)
{
    struct sh_tokens tokens;
    struct sh_position place = SH_POSITION_START;
    bool exporting = false;
    bool result = false;

    if (sh_lex(source, &tokens, NULL) != SH_PARSE_OK)
        return may_refer(source, name);
    for (size_t i = 0; i < tokens.count && !result; i++) {
        const struct sh_token *token = &tokens.items[i];

        if (token->kind == SH_HEREDOC || token->kind == SH_HEREDOC_STRIP) {
            /* The body is not a word. */
            result = may_refer(source, name);
        } else if (token->kind == SH_WORD) {
            size_t length = strlen(token->text);
            bool number = is_io_number(&tokens, i);
            enum sh_role role = sh_position_role(&place, token->text, length);

            sh_position_word(&place, token->text, length, number);
            result = word_refers(token->text, name)
                || (exporting && exports(token->text, name));
            if (role == SH_ROLE_RESERVED)
                exporting = false;
            if (role != SH_ROLE_NAME || number || is_assignment(token->text))
                continue;
            /* The name of the command. An expanded one may be an export. */
            exporting = is_export(token->text);
            result = result || is_dynamic(token->text) || sh_alias_find(token->text)
                || sh_function_find(token->text);
        } else if (!is_redirection(token->kind)) {
            exporting = false;
        }
        if (token->kind != SH_WORD)
            sh_position_operator(&place, token->kind);
    }
    sh_tokens_free(&tokens);
    return result;
}

/* The source without its line continuations, which can split a name. */
static char *join_lines(const char *source)
{
    char *joined = malloc(strlen(source) + 1);
    size_t length = 0;

    while (joined && *source) {
        if (source[0] == '\\' && source[1] == '\n') {
            source += 2;
            continue;
        }
        if (source[0] == '\\' && source[1])
            joined[length++] = *source++;
        joined[length++] = *source++;
    }
    if (joined)
        joined[length] = '\0';
    return joined;
}

/* As it is written, for a comment ends at its line, or with joined lines. */
static bool source_refers(const char *source, const char *name)
{
    char *joined;
    bool result = refers(source, name);

    if (result || !strstr(source, "\\\n"))
        return result;
    joined = join_lines(source);
    result = !joined || refers(joined, name);
    free(joined);
    return result;
}

/* Only a variable can carry a path into the source of another shell. */
static bool reachable(const struct sh_state *state, const char *source,
    const char *path)
{
    for (const struct sh_var *var = state->vars; var; var = var->next) {
        if (var->value && strstr(var->value, path)
            && (var->exported || source_refers(source, var->name)))
            return true;
    }
    /* It can be a positional parameter, which a function might read. */
    for (size_t i = 0; i < state->params.count; i++) {
        if (strstr(state->params.items[i], path)
            && (strchr(source, '$') || sh_function_name(0)))
            return true;
    }
    return false;
}

void sh_procsub_keep(const struct sh_state *state, const char *source)
{
    struct entry **link = &entries;

    while (*link) {
        struct entry *entry = *link;

        if (reachable(state, source, entry->path)) {
            link = &entry->next;
            continue;
        }
        *link = entry->next;
        free_entry(entry);
    }
}

bool sh_procsub_owns(int fd)
{
    for (const struct entry *entry = entries; entry; entry = entry->next) {
        if (entry->fd == fd)
            return true;
    }
    return false;
}

/* Only at the number in its path can a command open it, so only there may a
   command inherit it. */
static void set_fd(struct entry *entry, int fd)
{
    entry->fd = fd;
    fcntl(fd, F_SETFD, fd == entry->home ? 0 : FD_CLOEXEC);
}

bool sh_procsub_yield(const struct sh_redir *redirs, int fd, int *moved)
{
    *moved = -1;
    for (struct entry *entry = entries; entry; entry = entry->next) {
        if (entry->fd != fd)
            continue;
        *moved = reserve_fd(fd, redirs);
        if (*moved < 0)
            return false;
        close(fd);
        set_fd(entry, *moved);
        return true;
    }
    return true;
}

void sh_procsub_return(int moved, int fd)
{
    for (struct entry *entry = entries; entry; entry = entry->next) {
        int result;

        if (entry->fd != moved)
            continue;
        do {
            result = dup2(moved, fd);
        } while (result < 0 && errno == EINTR);
        if (result >= 0) {
            close(moved);
            set_fd(entry, fd);
        }
        return;
    }
}

/* Close every descriptor of one scope. */
static void close_scope(struct sh_procsub_scope *scope)
{
    struct entry **link = &entries;

    while (*link) {
        struct entry *entry = *link;

        if (entry->scope != scope && entry->scope != NULL) {
            link = &entry->next;
            continue;
        }
        *link = entry->next;
        if (entry->child > 0 && waitpid(entry->child, NULL, WNOHANG) == 0)
            remember(entry->child);
        free_entry(entry);
    }
}

void sh_procsub_scope_begin(struct sh_procsub_scope *scope,
    const struct sh_redir *redirs)
{
    reap();
    scope->redirs = redirs;
    scope->outer = current;
    current = scope;
}

void sh_procsub_scope_end(struct sh_procsub_scope *scope)
{
    close_scope(scope);
    if (current == scope)
        current = scope->outer;
}

char *sh_procsub_create(const struct sh_state *state, const char *list,
    bool output)
{
    const struct sh_redir *redirs = current ? current->redirs : NULL;
    struct entry *entry;
    int ends[2];
    pid_t child;
    int keep;
    char *path;
    sigset_t before;

    /* The child must not inherit output that is still in a buffer. */
    if (fflush(NULL) == EOF)
        return NULL;
    if (!make_pipe(ends))
        return NULL;
    child = sh_fork(state->interactive || !sh_trap_is_set(SIGINT), &before);
    if (child == 0) {
        run_list(state, list, ends, output, &before);
        _exit(127);
    }
    if (child < 0) {
        int error = errno;

        close(ends[0]);
        close(ends[1]);
        errno = error;
        return NULL;
    }
    /* Only one end stays open here; the other one lives in the child. */
    if (output) {
        close(ends[0]);
        keep = ends[1];
    } else {
        close(ends[1]);
        keep = ends[0];
    }
    {
        int original = keep;

        keep = reserve_fd(original, redirs);
        close(original);
    }
    if (keep < 0) {
        if (waitpid(child, NULL, WNOHANG) == 0)
            remember(child);
        return NULL;
    }
    path = descriptor_path(keep);
    entry = calloc(1, sizeof *entry);
    if (path && entry)
        entry->path = strdup(path);
    if (!path || !entry || !entry->path) {
        free(path);
        free(entry ? entry->path : NULL);
        free(entry);
        close(keep);
        if (waitpid(child, NULL, WNOHANG) == 0)
            remember(child);
        return NULL;
    }
    entry->fd = keep;
    entry->home = keep;
    entry->child = child;
    entry->output = output;
    entry->scope = current;
    entry->next = entries;
    entries = entry;
    return path;
}

bool sh_procsub_descriptor(const char *path, int *fd, bool *output)
{
    for (struct entry *entry = entries; entry; entry = entry->next) {
        if (strcmp(entry->path, path) == 0) {
            *fd = entry->fd;
            *output = entry->output;
            return true;
        }
    }
    return false;
}
