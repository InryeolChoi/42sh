#include "redir.h"
#include "fatal_signal.h"
#include "options.h"
#include "expansion.h"
#include "heredoc.h"
#include "procsub.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SAVED_FD_MIN 10

struct sh_redir_saved {
    int fd;
    int copy;
    int flags;
    int moved;
    struct sh_redir_saved *next;
    struct sh_redir_saved *outer;
};

static struct sh_redir_saved *active_scope;

static int print_error(const char *subject, const char *reason)
{
    dprintf(STDERR_FILENO, "42sh: %s: %s\n", subject, reason);
    return 1;
}

static int print_fd_error(int fd, int error)
{
    dprintf(STDERR_FILENO, "42sh: %d: %s\n", fd, strerror(error));
    return 1;
}

static int duplicate_to(int from, int to)
{
    int result;

    do {
        result = dup2(from, to);
    } while (result < 0 && errno == EINTR);
    return result;
}

static bool is_fd_allowed(int fd)
{
    long limit = sysconf(_SC_OPEN_MAX);

    return fd >= 0 && (limit < 0 || fd < limit);
}

static int move_fd(int from, int to)
{
    int error;

    if (from == to)
        return 0;
    error = duplicate_to(from, to) < 0 ? errno : 0;
    close(from);
    return error ? print_fd_error(to, error) : 0;
}

static int open_without_overwriting(const char *path)
{
    struct stat status;
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0666);

    if (fd >= 0 || errno != EEXIST)
        return fd;
    fd = open(path, O_WRONLY);
    if (fd >= 0 && fstat(fd, &status) == 0 && S_ISREG(status.st_mode)) {
        close(fd);
        fd = -1;
        errno = EEXIST;
    }
    return fd;
}

static int redirect_to_file(const struct sh_state *state, const struct sh_redir *redir,
    const char *path)
{
    bool new = redir->kind == SH_OUT && sh_option_on(state, SH_NOCLOBBER);
    int flags = O_RDONLY;
    int fd;

    if (redir->kind == SH_OUT || redir->kind == SH_CLOBBER)
        flags = O_WRONLY | O_CREAT | O_TRUNC;
    else if (redir->kind == SH_APPEND)
        flags = O_WRONLY | O_CREAT | O_APPEND;
    else if (redir->kind == SH_READ_WRITE)
        flags = O_RDWR | O_CREAT;
    do {
        sh_fatal_signal_wait_begin();
        fd = new ? open_without_overwriting(path) : open(path, flags, 0666);
        sh_fatal_signal_wait_end();
    } while (fd < 0 && errno == EINTR);
    if (fd < 0)
        return print_error(path, strerror(errno));
    return move_fd(fd, redir->fd);
}

static bool parse_fd_number(const char *text, int *number)
{
    int value = 0;

    if (!*text)
        return false;
    for (; *text; text++) {
        if (*text < '0' || *text > '9' || value > (INT_MAX - (*text - '0')) / 10)
            return false;
        value = value * 10 + (*text - '0');
    }
    *number = value;
    return true;
}

static bool is_saved_copy(const struct sh_redir_saved *saved, int fd)
{
    for (const struct sh_redir_saved *scope = saved; scope; scope = scope->outer) {
        for (const struct sh_redir_saved *entry = scope; entry; entry = entry->next) {
            if (entry->copy == fd)
                return true;
        }
    }
    return false;
}

static int redirect_to_fd(const struct sh_redir *redir, const char *operand,
    const struct sh_redir_saved *saved)
{
    int from;

    if (strcmp(operand, "-") == 0) {
        close(redir->fd);
        return 0;
    }
    if (!parse_fd_number(operand, &from))
        return print_error(operand, "invalid file descriptor");
    if (!is_fd_allowed(redir->fd))
        return print_fd_error(redir->fd, EBADF);
    if (is_saved_copy(saved, from) || sh_procsub_owns_fd(from))
        return print_error(operand, strerror(EBADF));
    if (duplicate_to(from, redir->fd) < 0)
        return print_error(operand, strerror(errno));
    return 0;
}

static int open_temporary_file(const char *directory, int *reader, int *writer)
{
    static const char name[] = "/42sh-XXXXXX";
    size_t length = strlen(directory);
    char *path = malloc(length + sizeof name);
    int error = 0;

    if (!path)
        return ENOMEM;
    memcpy(path, directory, length);
    memcpy(path + length, name, sizeof name);
    *writer = mkstemp(path);
    if (*writer < 0) {
        error = errno;
    } else {
        *reader = open(path, O_RDONLY);
        if (*reader < 0) {
            error = errno;
            close(*writer);
        }
        unlink(path);
    }
    free(path);
    return error;
}

static int write_all(int fd, const char *text)
{
    size_t left = strlen(text);

    while (left > 0) {
        ssize_t written = write(fd, text, left);

        if (written < 0 && errno != EINTR)
            return errno;
        if (written > 0) {
            text += written;
            left -= (size_t)written;
        }
    }
    return 0;
}

static int redirect_to_heredoc(struct sh_state *state,
    const struct sh_redir *redir)
{
    const struct sh_var *directory;
    const char *body = redir->heredoc;
    char *expanded = NULL;
    int reader = -1;
    int writer = -1;
    int error = ENOENT;

    if (!redir->heredoc)
        return print_error("here-document", "missing body");
    if (redir->heredoc_expand) {
        expanded = sh_expand_heredoc(state, redir->heredoc);
        if (!expanded)
            return SH_REDIR_EXPANSION;
        body = expanded;
    }
    directory = sh_var_find(state, "TMPDIR");
    if (directory && *directory->value)
        error = open_temporary_file(directory->value, &reader, &writer);
    if (error)
        error = open_temporary_file("/tmp", &reader, &writer);
    if (error) {
        free(expanded);
        return print_error("here-document", strerror(error));
    }
    error = write_all(writer, body);
    free(expanded);
    if (close(writer) < 0 && errno != EINTR && !error)
        error = errno;
    if (error) {
        close(reader);
        return print_error("here-document", strerror(error));
    }
    return move_fd(reader, redir->fd);
}

static int redirect_to_process_substitution(const struct sh_redir *redir, const char *path, int fd,
    bool output)
{
    bool wants_output = redir->kind == SH_OUT || redir->kind == SH_APPEND
        || redir->kind == SH_DUP_OUT || redir->kind == SH_CLOBBER;

    if (output != wants_output)
        return print_error(path, strerror(EACCES));
    if (duplicate_to(fd, redir->fd) < 0)
        return print_fd_error(redir->fd, errno);
    return 0;
}

static int apply_redirection(struct sh_state *state, const struct sh_redir *redir,
    const struct sh_redir_saved *saved)
{
    bool dup = redir->kind == SH_DUP_IN || redir->kind == SH_DUP_OUT;
    char *word;
    int fd;
    bool output;
    int result;

    if (!dup && !is_fd_allowed(redir->fd))
        return print_fd_error(redir->fd, EBADF);
    if (redir->kind == SH_HEREDOC)
        return redirect_to_heredoc(state, redir);
    word = sh_expand_string(state, redir->word);
    if (!word)
        return SH_REDIR_EXPANSION;
    if (sh_procsub_find_fd(word, &fd, &output)) {
        result = redirect_to_process_substitution(redir, word, fd, output);
        free(word);
        return result;
    }
    if (dup)
        result = redirect_to_fd(redir, word, saved);
    else
        result = redirect_to_file(state, redir, word);
    free(word);
    return result;
}

static int apply_redirections(struct sh_state *state,
    const struct sh_redir *redirs, const struct sh_redir_saved *saved)
{
    int result = 0;

    for (; redirs && result == 0; redirs = redirs->next)
        result = apply_redirection(state, redirs, saved);
    return result;
}

static bool is_redirection_target(const struct sh_redir *redirs, int fd)
{
    for (; redirs; redirs = redirs->next) {
        if (redirs->fd == fd)
            return true;
    }
    return false;
}

static int copy_fd_away_from_targets(const struct sh_redir *redirs, int fd)
{
    int copy = fcntl(fd, F_DUPFD_CLOEXEC, SAVED_FD_MIN);

    while (copy >= 0 && is_redirection_target(redirs, copy)) {
        int next = copy + 1;

        close(copy);
        copy = fcntl(fd, F_DUPFD_CLOEXEC, next);
    }
    return copy;
}

static bool move_saved_copies_away(const struct sh_redir *redirs)
{
    for (struct sh_redir_saved *scope = active_scope; scope; scope = scope->outer) {
        for (struct sh_redir_saved *entry = scope; entry; entry = entry->next) {
            int fd;

            if (entry->copy < 0 || !is_redirection_target(redirs, entry->copy))
                continue;
            fd = copy_fd_away_from_targets(redirs, entry->copy);
            if (fd < 0) {
                print_fd_error(entry->fd, errno);
                return false;
            }
            close(entry->copy);
            entry->copy = fd;
        }
    }
    return true;
}

int sh_redir_apply(struct sh_state *state, const struct sh_redir *redirs)
{
    int moved;

    if (!move_saved_copies_away(redirs))
        return 1;
    for (const struct sh_redir *r = redirs; r; r = r->next) {
        if (!sh_procsub_move_fd_away(redirs, r->fd, &moved))
            return print_fd_error(r->fd, errno);
    }
    return apply_redirections(state, redirs, active_scope);
}

static int save_fd(const struct sh_redir *redirs, int fd,
    struct sh_redir_saved **saved)
{
    struct sh_redir_saved *entry = malloc(sizeof *entry);

    if (!entry)
        return print_fd_error(fd, ENOMEM);
    entry->fd = fd;
    entry->copy = -1;
    if (!sh_procsub_move_fd_away(redirs, fd, &entry->moved)) {
        int error = errno;

        free(entry);
        return print_fd_error(fd, error);
    }
    entry->flags = fcntl(fd, F_GETFD);
    if (entry->flags >= 0) {
        entry->copy = copy_fd_away_from_targets(redirs, fd);
        if (entry->copy < 0) {
            int error = errno;

            free(entry);
            return print_fd_error(fd, error);
        }
    }
    entry->next = *saved;
    entry->outer = NULL;
    *saved = entry;
    return 0;
}

int sh_redir_apply_temporarily(struct sh_state *state, const struct sh_redir *redirs,
    struct sh_redir_saved **saved)
{
    int result = 0;

    *saved = NULL;
    if (!move_saved_copies_away(redirs))
        return 1;
    for (const struct sh_redir *r = redirs; r && result == 0; r = r->next)
        result = save_fd(redirs, r->fd, saved);
    if (result == 0) {
        if (*saved) {
            (*saved)->outer = active_scope;
            active_scope = *saved;
        }
        result = apply_redirections(state, redirs, active_scope);
    }
    if (result != 0) {
        sh_redir_undo(*saved);
        *saved = NULL;
    }
    return result;
}

void sh_redir_make_permanent(struct sh_redir_saved *saved)
{
    if (saved && saved == active_scope)
        active_scope = saved->outer;
    while (saved) {
        struct sh_redir_saved *next = saved->next;

        if (saved->copy >= 0)
            close(saved->copy);
        free(saved);
        saved = next;
    }
}

int sh_redir_undo(struct sh_redir_saved *saved)
{
    int result = 0;

    if (saved && saved == active_scope)
        active_scope = saved->outer;
    for (struct sh_redir_saved *entry = saved; entry; entry = entry->next) {
        if (entry->copy < 0) {
            close(entry->fd);
        } else {
            if (duplicate_to(entry->copy, entry->fd) < 0
                || fcntl(entry->fd, F_SETFD, entry->flags) < 0)
                result = 1;
            close(entry->copy);
        }
    }
    while (saved) {
        struct sh_redir_saved *next = saved->next;

        if (saved->moved >= 0)
            sh_procsub_move_fd_back(saved->moved, saved->fd);
        free(saved);
        saved = next;
    }
    return result;
}

void sh_redir_undo_all(void)
{
    while (active_scope)
        sh_redir_undo(active_scope);
}

void sh_redir_close_saved_in_child(void)
{
    while (active_scope)
        sh_redir_make_permanent(active_scope);
}
