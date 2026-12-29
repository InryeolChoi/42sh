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

#define PROCSUB_FD_MIN 10

struct entry {
    int fd;
    int home;
    pid_t child;
    char *path;
    bool output;
    struct sh_procsub_scope *scope;
    struct entry *next;
};

static struct sh_procsub_scope *current;
static struct entry *entries;

static pid_t *waiting;
static size_t waiting_count;
static size_t waiting_capacity;
static sigset_t saved_mask;

static bool is_redirection_target(const struct sh_redir *redirs, int fd)
{
    for (; redirs; redirs = redirs->next) {
        if (redirs->fd == fd)
            return true;
    }
    return false;
}

static int duplicate_above_standard_fds(int end, const struct sh_redir *redirs)
{
    int fd = fcntl(end, F_DUPFD, PROCSUB_FD_MIN);

    while (fd >= 0 && is_redirection_target(redirs, fd)) {
        int next = fd + 1;

        close(fd);
        fd = fcntl(end, F_DUPFD, next);
    }
    return fd;
}

static bool open_pipe_above_standard_fds(int ends[2])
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

static void reset_signals(void)
{
    static const int signals[] = {SIGINT, SIGQUIT, SIGTSTP, SIGTTIN, SIGTTOU,
        SIGPIPE, SIGCHLD};
    struct sigaction standard = {.sa_handler = SIG_DFL};

    sigemptyset(&standard.sa_mask);
    for (size_t i = 0; i < sizeof signals / sizeof *signals; i++)
        sigaction(signals[i], &standard, NULL);
}

static void run_list(const struct sh_state *state, const char *list,
    int ends[2], bool output, const sigset_t *before)
{
    struct sh_state copy = *state;
    struct sh_jobs jobs;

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
    sh_trap_reset_in_child(&copy);
    sh_redir_close_saved_in_child();
    sh_jobs_inherit(&jobs, state->jobs, NULL);
    copy.jobs = &jobs;
    copy.interactive = false;
    copy.exec_in_place = false;
    copy.exit_requested = false;
    copy.already_echoed = true;
    if (!sh_eval_text(&copy, list))
        copy.last_status = 0;
    copy.last_status = sh_trap_run_exit(&copy, copy.last_status);
    if (fflush(NULL) == EOF && copy.last_status == 0)
        copy.last_status = 1;
    _exit(copy.last_status);
}

static const char *descriptor_directory(void)
{
    static const char *directory;

    if (directory)
        return directory;
    directory = "/dev/fd";
    if (access(directory, F_OK) != 0)
        directory = "/proc/self/fd";
    return directory;
}

static char *descriptor_path(int fd)
{
    const char *directory = descriptor_directory();
    size_t size = strlen(directory) + 32;
    char *path = malloc(size);

    if (!path)
        return NULL;
    snprintf(path, size, "%s/%d", directory, fd);
    return path;
}

static void block_child_signal(void)
{
    sigset_t set;

    sigemptyset(&set);
    sigaddset(&set, SIGCHLD);
    sigprocmask(SIG_BLOCK, &set, &saved_mask);
}

static void unblock_child_signal(void)
{
    sigprocmask(SIG_SETMASK, &saved_mask, NULL);
}

static void collect_finished_children(int signal)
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

static void install_child_handler(void)
{
    struct sigaction action = {.sa_handler = collect_finished_children};

    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART;
    sigaction(SIGCHLD, &action, NULL);
}

static bool remember_child(pid_t child)
{
    bool ok = true;

    install_child_handler();
    block_child_signal();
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
    if (ok && waitpid(child, NULL, WNOHANG) == 0)
        waiting[waiting_count++] = child;
    unblock_child_signal();
    return ok;
}

static void reap_children(void)
{
    size_t kept = 0;

    block_child_signal();
    for (size_t i = 0; i < waiting_count; i++) {
        pid_t result = waitpid(waiting[i], NULL, WNOHANG);

        if (result == 0)
            waiting[kept++] = waiting[i];
    }
    waiting_count = kept;
    unblock_child_signal();
}

static void free_entry(struct entry *entry)
{
    close(entry->fd);
    free(entry->path);
    free(entry);
}

static bool is_name_character(char c)
{
    return c == '_' || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z')
        || (c >= 'A' && c <= 'Z');
}

static const char *skip_exact_name(const char *text, const char *name)
{
    size_t length = strlen(name);

    if (strncmp(text, name, length) != 0 || is_name_character(text[length]))
        return NULL;
    return text + length;
}

static bool has_expansion_of(const char *text, const char *name)
{
    while ((text = strchr(text, '$'))) {
        text++;
        if (*text == '{')
            text++;
        if (*text == '#')
            text++;
        if (skip_exact_name(text, name))
            return true;
    }
    return false;
}

static bool contains_name(const char *text, const char *name)
{
    for (const char *at = text; (at = strstr(at, name)); at++) {
        if ((at == text || !is_name_character(at[-1])) && skip_exact_name(at, name))
            return true;
    }
    return false;
}

static char *copy_without_quotes(const char *text)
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

static bool may_refer_to(const char *text, const char *name)
{
    char *stripped;
    bool result;

    if (strpbrk(text, "$`"))
        return true;
    stripped = copy_without_quotes(text);
    result = !stripped || contains_name(stripped, name);
    free(stripped);
    return result;
}

static bool source_refers_to(const char *source, const char *name);

static bool part_refers_to(const char *begin, const char *end, const char *name)
{
    char *part = strndup(begin, (size_t)(end - begin));
    bool result = !part || source_refers_to(part, name);

    free(part);
    return result;
}

static bool word_refers_to(const char *text, const char *name)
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
            const char *end = sh_substitution_text_end(text);

            if (!end || part_refers_to(text + 2, end - 1, name))
                return true;
            text = end;
        } else if (*text == '`') {
            return may_refer_to(text, name);
        } else if (text[0] == '$' && (text[1] == '{' || text[1] == '(')) {
            const char *inside = text + 2;

            if (text[1] == '(')
                inside++;
            return has_expansion_of(text, name) || strchr(text, '`') || strstr(inside, "$(");
        } else if (*text == '$' && skip_exact_name(text + 1, name)) {
            return true;
        } else {
            if (*text == '"')
                quoted = !quoted;
            text++;
        }
    }
    return false;
}

static bool argument_exports(const char *text, const char *name)
{
    size_t length = strcspn(text, "=$`");
    char *stripped;
    bool result;

    if (text[length] == '$' || text[length] == '`')
        return true;
    stripped = copy_without_quotes(text);
    result = !stripped || contains_name(stripped, name);
    free(stripped);
    return result;
}

static bool is_assignment(const char *text)
{
    const char *equals = text;

    while (is_name_character(*equals))
        equals++;
    return equals > text && *equals == '=';
}

static bool has_expansion(const char *text)
{
    const char *bracket = strchr(text, '[');

    return strpbrk(text, "$`*?") || (bracket && strchr(bracket, ']'));
}

static bool is_export_command(const char *text)
{
    char *stripped = copy_without_quotes(text);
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

static bool is_io_number(const struct sh_tokens *tokens, size_t i)
{
    const struct sh_token *token = &tokens->items[i];

    return i + 1 < tokens->count && token->end == token[1].begin
        && (is_redirection(token[1].kind) || token[1].kind == SH_HEREDOC
            || token[1].kind == SH_HEREDOC_STRIP)
        && *token->text && !token->text[strspn(token->text, "0123456789")];
}

static bool source_refers_to(const char *source, const char *name)
{
    struct sh_tokens tokens;
    struct sh_position place = SH_POSITION_START;
    bool exporting = false;
    bool result = false;

    if (sh_lex(source, &tokens, NULL) != SH_PARSE_OK)
        return may_refer_to(source, name);
    for (size_t i = 0; i < tokens.count && !result; i++) {
        const struct sh_token *token = &tokens.items[i];

        if (token->kind == SH_HEREDOC || token->kind == SH_HEREDOC_STRIP) {
            result = may_refer_to(source, name);
        } else if (token->kind == SH_WORD) {
            size_t length = strlen(token->text);
            bool number = is_io_number(&tokens, i);
            enum sh_role role = sh_position_word_role(&place, token->text, length);

            sh_position_pass_word(&place, token->text, length, number);
            result = word_refers_to(token->text, name)
                || (exporting && argument_exports(token->text, name));
            if (role == SH_ROLE_RESERVED)
                exporting = false;
            if (role != SH_ROLE_NAME || number || is_assignment(token->text))
                continue;
            exporting = is_export_command(token->text);
            result = result || has_expansion(token->text) || sh_alias_find(token->text)
                || sh_function_find(token->text);
        } else if (!is_redirection(token->kind)) {
            exporting = false;
        }
        if (token->kind != SH_WORD)
            sh_position_pass_operator(&place, token->kind);
    }
    sh_tokens_free(&tokens);
    return result;
}

static char *copy_without_continuations(const char *source)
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

static bool any_form_refers_to(const char *source, const char *name)
{
    char *joined;
    bool result = source_refers_to(source, name);

    if (result || !strstr(source, "\\\n"))
        return result;
    joined = copy_without_continuations(source);
    result = !joined || source_refers_to(joined, name);
    free(joined);
    return result;
}

static bool is_path_needed(const struct sh_state *state, const char *source,
    const char *path)
{
    for (const struct sh_var *var = state->vars; var; var = var->next) {
        if (var->value && strstr(var->value, path)
            && (var->exported || any_form_refers_to(source, var->name)))
            return true;
    }
    for (size_t i = 0; i < state->params.count; i++) {
        if (strstr(state->params.items[i], path)
            && (strchr(source, '$') || sh_function_name(0)))
            return true;
    }
    return false;
}

void sh_procsub_close_unused(const struct sh_state *state, const char *source)
{
    struct entry **link = &entries;

    while (*link) {
        struct entry *entry = *link;

        if (is_path_needed(state, source, entry->path)) {
            link = &entry->next;
            continue;
        }
        *link = entry->next;
        free_entry(entry);
    }
}

bool sh_procsub_owns_fd(int fd)
{
    for (const struct entry *entry = entries; entry; entry = entry->next) {
        if (entry->fd == fd)
            return true;
    }
    return false;
}

static void set_entry_fd(struct entry *entry, int fd)
{
    entry->fd = fd;
    fcntl(fd, F_SETFD, fd == entry->home ? 0 : FD_CLOEXEC);
}

bool sh_procsub_move_fd_away(const struct sh_redir *redirs, int fd, int *moved)
{
    *moved = -1;
    for (struct entry *entry = entries; entry; entry = entry->next) {
        if (entry->fd != fd)
            continue;
        *moved = duplicate_above_standard_fds(fd, redirs);
        if (*moved < 0)
            return false;
        close(fd);
        set_entry_fd(entry, *moved);
        return true;
    }
    return true;
}

void sh_procsub_move_fd_back(int moved, int fd)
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
            set_entry_fd(entry, fd);
        }
        return;
    }
}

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
            remember_child(entry->child);
        free_entry(entry);
    }
}

void sh_procsub_scope_begin(struct sh_procsub_scope *scope,
    const struct sh_redir *redirs)
{
    reap_children();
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

static void remember_if_running(pid_t child)
{
    if (waitpid(child, NULL, WNOHANG) == 0)
        remember_child(child);
}

static bool add_entry(const char *path, int fd, pid_t child, bool output)
{
    struct entry *entry = calloc(1, sizeof *entry);

    if (!entry)
        return false;
    entry->path = strdup(path);
    if (!entry->path) {
        free(entry);
        return false;
    }
    entry->fd = fd;
    entry->home = fd;
    entry->child = child;
    entry->output = output;
    entry->scope = current;
    entry->next = entries;
    entries = entry;
    return true;
}

static pid_t start_list(const struct sh_state *state, const char *list, int ends[2], bool output)
{
    sigset_t before;
    pid_t child = sh_fork_holding_sigint(state->interactive || !sh_trap_is_set(SIGINT), &before);

    if (child == 0) {
        run_list(state, list, ends, output, &before);
        _exit(127);
    }
    if (child < 0) {
        int error = errno;

        close(ends[0]);
        close(ends[1]);
        errno = error;
    }
    return child;
}

char *sh_procsub_create(const struct sh_state *state, const char *list,
    bool output)
{
    const struct sh_redir *redirs = current ? current->redirs : NULL;
    int ends[2];
    pid_t child;
    int fd;
    char *path;

    if (fflush(NULL) == EOF || !open_pipe_above_standard_fds(ends))
        return NULL;
    child = start_list(state, list, ends, output);
    if (child < 0)
        return NULL;
    close(ends[!output]);
    fd = duplicate_above_standard_fds(ends[output], redirs);
    close(ends[output]);
    if (fd < 0) {
        remember_if_running(child);
        return NULL;
    }
    path = descriptor_path(fd);
    if (!path || !add_entry(path, fd, child, output)) {
        free(path);
        close(fd);
        remember_if_running(child);
        return NULL;
    }
    return path;
}

bool sh_procsub_find_fd(const char *path, int *fd, bool *output)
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
