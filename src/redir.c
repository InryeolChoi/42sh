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

/* Keep saved descriptors away from those scripts usually name. */
#define SAVED_FD_MIN 10

struct sh_redir_saved {
    int fd;
    int copy;  /* Duplicate of the original, or -1 if fd was closed. */
    int flags; /* Original descriptor flags. */
    int moved; /* Where the process substitution at fd went, or -1. */
    struct sh_redir_saved *next;
    struct sh_redir_saved *outer;
};

static struct sh_redir_saved *active_scope;

static int redir_error(const char *subject, const char *reason)
{
    dprintf(STDERR_FILENO, "42sh: %s: %s\n", subject, reason);
    return 1;
}

static int redir_fd_error(int fd, int error)
{
    dprintf(STDERR_FILENO, "42sh: %d: %s\n", fd, strerror(error));
    return 1;
}

static int redir_dup2(int from, int to)
{
    int result;

    do {
        result = dup2(from, to);
    } while (result < 0 && errno == EINTR);
    return result;
}

/* Would the system accept fd as a new descriptor? */
static bool redir_fd_allowed(int fd)
{
    long limit = sysconf(_SC_OPEN_MAX);

    return fd >= 0 && (limit < 0 || fd < limit);
}

/* Move an owned descriptor to its target. open may have hit it already. */
static int redir_move(int from, int to)
{
    int error;

    if (from == to)
        return 0;
    error = redir_dup2(from, to) < 0 ? errno : 0;
    close(from);
    return error ? redir_fd_error(to, error) : 0;
}

/* With noclobber > makes files but only writes to those that are no regular ones. */
static int redir_open_new(const char *path)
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

static int redir_file(const struct sh_state *state, const struct sh_redir *redir,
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
        fd = new ? redir_open_new(path) : open(path, flags, 0666);
        sh_fatal_signal_wait_end();
    } while (fd < 0 && errno == EINTR); /* Opening a FIFO can block. */
    if (fd < 0)
        return redir_error(path, strerror(errno));
    return redir_move(fd, redir->fd);
}

/* Parse a non-empty string of decimal digits that fits an int. */
static bool redir_number(const char *text, int *number)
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

/*
 * Is fd a private copy? Copies take closed descriptors that no redirection in
 * the list targets, so to the user such an fd is always closed.
 */
static bool redir_hidden(const struct sh_redir_saved *saved, int fd)
{
    for (const struct sh_redir_saved *scope = saved; scope; scope = scope->outer) {
        for (const struct sh_redir_saved *entry = scope; entry; entry = entry->next) {
            if (entry->copy == fd)
                return true;
        }
    }
    return false;
}

static int redir_dup(const struct sh_redir *redir, const char *operand,
    const struct sh_redir_saved *saved)
{
    int from;

    if (strcmp(operand, "-") == 0) {
        close(redir->fd); /* Closing a closed descriptor is not an error. */
        return 0;
    }
    if (!redir_number(operand, &from))
        return redir_error(operand, "invalid file descriptor");
    if (!redir_fd_allowed(redir->fd))
        return redir_fd_error(redir->fd, EBADF);
    if (redir_hidden(saved, from) || sh_procsub_owns(from))
        return redir_error(operand, strerror(EBADF));
    if (redir_dup2(from, redir->fd) < 0)
        return redir_error(operand, strerror(errno));
    return 0;
}

/* Open one new file twice, then unlink it. Returns 0 or an errno value. */
static int redir_temp_in(const char *directory, int *reader, int *writer)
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
        /* A second open gives the command a read-only view at offset 0. */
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

static int redir_write_all(int fd, const char *text)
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

/* A file, unlike a pipe, holds any amount of text before anyone reads it. */
static int redir_heredoc(struct sh_state *state,
    const struct sh_redir *redir)
{
    const struct sh_var *directory;
    const char *body = redir->heredoc;
    char *expanded = NULL;
    int reader = -1;
    int writer = -1;
    int error = ENOENT;

    if (!redir->heredoc)
        return redir_error("here-document", "missing body");
    if (redir->heredoc_expand) {
        expanded = sh_expand_heredoc(state, redir->heredoc);
        if (!expanded)
            return SH_REDIR_EXPANSION;
        body = expanded;
    }
    directory = sh_var_find(state, "TMPDIR");
    if (directory && *directory->value)
        error = redir_temp_in(directory->value, &reader, &writer);
    if (error)
        error = redir_temp_in("/tmp", &reader, &writer);
    if (error) {
        free(expanded);
        return redir_error("here-document", strerror(error));
    }
    error = redir_write_all(writer, body);
    free(expanded);
    if (close(writer) < 0 && errno != EINTR && !error)
        error = errno;
    if (error) {
        close(reader);
        return redir_error("here-document", strerror(error));
    }
    return redir_move(reader, redir->fd);
}

/*
 * A process substitution is a descriptor that is already open, so the
 * command uses it as it is instead of opening a file of that name.
 */
static int redir_subst(const struct sh_redir *redir, const char *path, int fd,
    bool output)
{
    bool wants_output = redir->kind == SH_OUT || redir->kind == SH_APPEND
        || redir->kind == SH_DUP_OUT || redir->kind == SH_CLOBBER;

    if (output != wants_output)
        return redir_error(path, strerror(EACCES));
    if (redir_dup2(fd, redir->fd) < 0)
        return redir_fd_error(redir->fd, errno);
    return 0;
}

static int redir_one(struct sh_state *state, const struct sh_redir *redir,
    const struct sh_redir_saved *saved)
{
    bool dup = redir->kind == SH_DUP_IN || redir->kind == SH_DUP_OUT;
    char *word;
    int fd;
    bool output;
    int result;

    /* Check first, so an impossible target does not truncate a file. */
    if (!dup && !redir_fd_allowed(redir->fd))
        return redir_fd_error(redir->fd, EBADF);
    if (redir->kind == SH_HEREDOC)
        return redir_heredoc(state, redir);
    word = sh_expand_string(state, redir->word);
    if (!word)
        return SH_REDIR_EXPANSION;
    if (sh_procsub_descriptor(word, &fd, &output)) {
        result = redir_subst(redir, word, fd, output);
        free(word);
        return result;
    }
    result = dup ? redir_dup(redir, word, saved) : redir_file(state, redir, word);
    free(word);
    return result;
}

static int redir_list(struct sh_state *state,
    const struct sh_redir *redirs, const struct sh_redir_saved *saved)
{
    int result = 0;

    for (; redirs && result == 0; redirs = redirs->next)
        result = redir_one(state, redirs, saved);
    return result;
}

static bool redir_targets(const struct sh_redir *redirs, int fd)
{
    for (; redirs; redirs = redirs->next) {
        if (redirs->fd == fd)
            return true;
    }
    return false;
}

/* Duplicate fd where no redirection in the list will overwrite the copy. */
static int redir_copy(const struct sh_redir *redirs, int fd)
{
    int copy = fcntl(fd, F_DUPFD_CLOEXEC, SAVED_FD_MIN);

    while (copy >= 0 && redir_targets(redirs, copy)) {
        int next = copy + 1;

        close(copy);
        copy = fcntl(fd, F_DUPFD_CLOEXEC, next);
    }
    return copy;
}

static bool relocate_hidden(const struct sh_redir *redirs)
{
    for (struct sh_redir_saved *scope = active_scope; scope; scope = scope->outer) {
        for (struct sh_redir_saved *entry = scope; entry; entry = entry->next) {
            int fd;

            if (entry->copy < 0 || !redir_targets(redirs, entry->copy))
                continue;
            fd = redir_copy(redirs, entry->copy);
            if (fd < 0) {
                redir_fd_error(entry->fd, errno);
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

    if (!relocate_hidden(redirs))
        return 1;
    for (const struct sh_redir *r = redirs; r; r = r->next) {
        if (!sh_procsub_yield(redirs, r->fd, &moved))
            return redir_fd_error(r->fd, errno);
    }
    return redir_list(state, redirs, active_scope);
}

/* A repeated fd is saved again; restoring both copies is harmless. */
static int redir_save(const struct sh_redir *redirs, int fd,
    struct sh_redir_saved **saved)
{
    struct sh_redir_saved *entry = malloc(sizeof *entry);

    if (!entry)
        return redir_fd_error(fd, ENOMEM);
    entry->fd = fd;
    entry->copy = -1;
    if (!sh_procsub_yield(redirs, fd, &entry->moved)) {
        int error = errno;

        free(entry);
        return redir_fd_error(fd, error);
    }
    entry->flags = fcntl(fd, F_GETFD);
    if (entry->flags >= 0) {
        entry->copy = redir_copy(redirs, fd);
        if (entry->copy < 0) {
            int error = errno;

            free(entry);
            return redir_fd_error(fd, error);
        }
    }
    entry->next = *saved;
    entry->outer = NULL;
    *saved = entry;
    return 0;
}

int sh_redir_begin(struct sh_state *state, const struct sh_redir *redirs,
    struct sh_redir_saved **saved)
{
    int result = 0;

    *saved = NULL;
    if (!relocate_hidden(redirs))
        return 1;
    for (const struct sh_redir *r = redirs; r && result == 0; r = r->next)
        result = redir_save(redirs, r->fd, saved);
    if (result == 0) {
        if (*saved) {
            (*saved)->outer = active_scope;
            active_scope = *saved;
        }
        result = redir_list(state, redirs, active_scope);
    }
    if (result != 0) {
        sh_redir_end(*saved);
        *saved = NULL;
    }
    return result;
}

void sh_redir_keep(struct sh_redir_saved *saved)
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

int sh_redir_end(struct sh_redir_saved *saved)
{
    int result = 0;

    if (saved && saved == active_scope)
        active_scope = saved->outer;
    for (struct sh_redir_saved *entry = saved; entry; entry = entry->next) {
        if (entry->copy < 0) {
            close(entry->fd);
        } else {
            if (redir_dup2(entry->copy, entry->fd) < 0
                || fcntl(entry->fd, F_SETFD, entry->flags) < 0)
                result = 1;
            close(entry->copy);
        }
    }
    /* Now every target is free that a process substitution had to leave. */
    while (saved) {
        struct sh_redir_saved *next = saved->next;

        if (saved->moved >= 0)
            sh_procsub_return(saved->moved, saved->fd);
        free(saved);
        saved = next;
    }
    return result;
}

void sh_redir_restore_all(void)
{
    while (active_scope)
        sh_redir_end(active_scope);
}

void sh_redir_enter_child(void)
{
    while (active_scope)
        sh_redir_keep(active_scope);
}
