#ifndef SH_HISTORY_H
#define SH_HISTORY_H

#include "shell.h"

/*
 * Command history on top of the GNU History list, which Readline shares, so
 * its history keys and Ctrl-R see the same entries. The list is global to the
 * process and so is this session. Before sh_history_init, or after
 * sh_history_destroy, nothing is recorded.
 *
 * An interactive shell does, for each line it reads:
 *
 *     result = sh_history_expand(source so far, line, &expanded);
 *     ERROR: drop the command. EXPANDED: show the new line and go on with it.
 *     PRINT_ONLY: show it, sh_history_add it, and do not run it.
 *     Once the command is complete: sh_history_add(source); execute it.
 *
 * and calls sh_history_persist, then sh_history_destroy when it exits.
 * Heredoc bodies read apart from the source should not be expanded. They are
 * part of the entry only if the caller puts them into the text it adds.
 *
 * GNU History itself ends the process if it runs out of memory.
 */

/*
 * Start a session from shell variables. HISTFILE names the file; if unset it is
 * $HOME/.42sh_history, and if empty there is none. HISTSIZE limits the entries
 * in memory (default 500). Loads the file; a missing one is not an error. On
 * false, after a diagnostic, history works but will not be saved.
 */
bool sh_history_init(const struct sh_state *state);

/*
 * Append the entries not yet saved to the file, creating it with mode 0600.
 * Entries of concurrent sessions are kept. May be repeated; call it between
 * commands, not while one runs, as fc replaces its own entry. Does nothing in a
 * forked child. False after a diagnostic; the entries can then be retried.
 */
bool sh_history_persist(void);

/* Forget everything without saving. */
void sh_history_destroy(void);

/* The number that the next command will have. */
int sh_history_next(void);

/*
 * Record a complete command, possibly of several lines, just before it runs.
 * Trailing newlines are dropped and blank commands skipped.
 */
void sh_history_add(const char *command);

enum sh_history_result {
    SH_HISTORY_UNCHANGED,
    SH_HISTORY_EXPANDED,
    SH_HISTORY_PRINT_ONLY, /* The :p modifier was used. */
    SH_HISTORY_ERROR       /* Reported on standard error. */
};

/*
 * Expand !!, !word, !number, !-number and the other GNU History forms in one
 * line. Single quotes and backslashes inhibit it. before is the part of the
 * command already read, which tells whether the line starts inside quotes; it
 * may be null. Except on error, *expanded is the text to use, even if
 * unchanged, and the caller frees it. A trailing newline is kept.
 */
enum sh_history_result sh_history_expand(const char *before, const char *line,
    char **expanded);

/*
 * Parse and execute source in the current shell, as if it had been typed, and
 * return its status. It must not expand or add history: fc does the latter.
 * source may have several lines, and need not end with a newline.
 */
typedef int sh_history_runner(struct sh_state *state, const char *source);

/*
 * The fc builtin:
 *     fc [-r] [-e editor] [first [last]]
 *     fc -l [-nr] [first [last]]
 *     fc -s [old=new] [first]
 * The editor is also started through run, with the file as a further argument;
 * it comes from -e, FCEDIT or ed. Returns the status of the commands, 1 on
 * failure and 2 on wrong usage. If run sets exit_requested, that is the status
 * to exit with.
 */
int sh_history_fc(struct sh_state *state, char *const argv[],
    sh_history_runner *run);

#endif
