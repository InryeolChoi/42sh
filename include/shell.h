#ifndef SHELL_H
#define SHELL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <sys/types.h>

enum sh_token_kind {
    SH_WORD, SH_NEWLINE, SH_SEMI, SH_AMP, SH_AND, SH_OR, SH_PIPE,
    SH_IN, SH_OUT, SH_APPEND, SH_HEREDOC, SH_HEREDOC_STRIP, SH_DUP_IN,
    SH_DUP_OUT, SH_CLOBBER, SH_READ_WRITE, SH_END, SH_OPEN, SH_CLOSE, SH_DSEMI,
    SH_FALL_THROUGH /* ";&" */
};

struct sh_token {
    enum sh_token_kind kind;
    char *text;
    size_t begin;
    size_t end;
};

struct sh_tokens {
    struct sh_token *items;
    size_t count;
};

enum sh_parse_result { SH_PARSE_OK, SH_PARSE_SYNTAX, SH_PARSE_INCOMPLETE, SH_PARSE_NOMEM };

struct sh_redir {
    enum sh_token_kind kind;
    int fd;
    char *word;
    char *heredoc;
    bool heredoc_expand;
    bool heredoc_strip;
    struct sh_redir *next;
};

/*
 * SH_NOT, SH_ASYNC, SH_SUBSHELL and SH_GROUP hold their list as left. The others:
 *   SH_IF             left: SH_PARTS of the condition and of
 *                     another SH_PARTS: the list, and an SH_IF or list for else
 *   SH_WHILE SH_UNTIL left: SH_PARTS of the condition and the list
 *   SH_FOR            words: the name and what follows in; left: the list
 *   SH_CASE           words: the subject; left: the first SH_ITEM
 *   SH_ITEM           words: patterns; left: the list or null; right: the next one
 *   SH_FUNCTION       words: the name; left: the body, which can be shared
 */
enum sh_node_kind {
    SH_COMMAND, SH_SEQUENCE, SH_ASYNC, SH_IF_AND, SH_IF_OR, SH_PIPELINE,
    SH_SUBSHELL, SH_GROUP, SH_NOT, SH_IF, SH_WHILE, SH_UNTIL, SH_FOR, SH_CASE,
    SH_FUNCTION, SH_PARTS, SH_ITEM
};

struct sh_node {
    enum sh_node_kind kind;
    struct sh_node *left;
    struct sh_node *right;
    size_t begin;
    size_t end;
    char **words;
    size_t word_count;
    struct sh_redir *redirs;
    bool falls_through; /* An SH_ITEM: the list of the next one runs, too. */
    unsigned references; /* Of functions, besides the tree. sh_node_free drops one. */
};

struct sh_var {
    char *name;
    char *value;
    bool exported;
    bool readonly;
    bool has_value;
    struct sh_var *next;
};

struct sh_jobs;

/* Positional parameters, from $1 on. */
struct sh_params {
    char **items;
    size_t count;
    char **owned; /* To be freed with its strings, or null. */
};

/* Why commands are being skipped. */
enum sh_jump { SH_JUMP_NONE, SH_JUMP_BREAK, SH_JUMP_CONTINUE, SH_JUMP_RETURN, SH_JUMP_INTERRUPT };

struct sh_state {
    struct sh_var *vars;
    struct sh_jobs *jobs;
    const char *command_line;
    bool echoed; /* What is evaluated is part of what verbose has already printed. */
    size_t line; /* The number of its first line in the input that it is from. */
    size_t command_begin;
    size_t command_end;
    bool exit_warning;
    bool runs_in_own_process;
    bool exec_in_place;
    int last_status;
    bool interactive;
    bool started_interactive;
    bool reads_input; /* Commands come from the standard input. */
    bool exit_requested;
    pid_t last_pid;
    pid_t pid; /* That of the shell, also in its subshells. */
    const char *name; /* $0 */
    struct sh_params params;
    enum sh_jump jump;
    unsigned jump_count; /* Loops that a break or continue still concerns. */
    unsigned loops; /* Around the current command, in its function. */
    unsigned functions;
    unsigned depth;
    unsigned options; /* Of enum sh_option. */
    unsigned tested; /* If not 0, a failure is expected and errexit does nothing. */
    size_t option_offset; /* Of getopts in its argument. Setting OPTIND resets it. */
};

enum sh_parse_result sh_lex(const char *source, struct sh_tokens *out, size_t *error);
/* Only the first token. The caller frees its text. */
enum sh_parse_result sh_lex_token(const char *source, struct sh_token *token);
void sh_tokens_free(struct sh_tokens *tokens);
enum sh_parse_result sh_parse(const struct sh_tokens *tokens, struct sh_node **out, size_t *error);
void sh_node_free(struct sh_node *node);

bool sh_state_init(struct sh_state *state, char *const envp[]);
void sh_state_destroy(struct sh_state *state);
bool sh_name_valid(const char *name);
const struct sh_var *sh_var_find(const struct sh_state *state, const char *name);
bool sh_var_set(struct sh_state *state, const char *name, const char *value, bool exported);
bool sh_var_export(struct sh_state *state, const char *name);
/* Make a variable readonly, if need be without a value. */
bool sh_var_lock(struct sh_state *state, const char *name);
/*
 * False, after a diagnostic, for a readonly variable. Setting such a one fails and
 * unsetting does nothing, both without a word.
 */
bool sh_var_writable(const struct sh_state *state, const char *name);
/* The line of the current command, for LINENO. */
size_t sh_line_number(const struct sh_state *state);
/* Copy the strings, which can be some of the current ones, or drop all but them. */
bool sh_params_set(struct sh_params *params, char *const items[]);
void sh_params_free(struct sh_params *params);
void sh_var_unset(struct sh_state *state, const char *name);
char **sh_env_build(const struct sh_state *state);
void sh_env_free(char **envp);

char *sh_expand_word(const struct sh_state *state, const char *raw);
char *sh_command_text(const struct sh_state *state);
int sh_execute(struct sh_state *state, const struct sh_node *node);

bool sh_eval_stream(struct sh_state *state, FILE *input);
bool sh_eval_text(struct sh_state *state, const char *text);
/*
 * Run commands in the middle of another one, such as eval. The status is that of
 * the last one, or 0 if there is none. False after a syntax error. echoed: the text
 * is part of a command, so verbose does not print it again.
 */
bool sh_eval_source(struct sh_state *state, const char *text, size_t first_line, bool echoed);
const char *sh_substitution_end(const char *source);
const char *sh_procsub_end(const char *source);
char *sh_capture_expansion(const struct sh_state *state, const char **raw, int *status);
char *sh_capture_subshell(const struct sh_state *state, const char *source, int *status);

#endif
