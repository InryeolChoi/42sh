#ifndef SHELL_H
#define SHELL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <sys/types.h>

enum sh_token_kind {
    SH_WORD, SH_NEWLINE, SH_SEMI, SH_AMP, SH_AND, SH_OR, SH_PIPE,
    SH_IN, SH_OUT, SH_APPEND, SH_HEREDOC, SH_HEREDOC_STRIP, SH_DUP_IN,
    SH_DUP_OUT, SH_END, SH_OPEN, SH_CLOSE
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

enum sh_node_kind { SH_COMMAND, SH_SEQUENCE, SH_ASYNC, SH_IF_AND, SH_IF_OR, SH_PIPELINE, SH_SUBSHELL, SH_GROUP };

struct sh_node {
    enum sh_node_kind kind;
    struct sh_node *left;
    struct sh_node *right;
    size_t begin;
    size_t end;
    char **words;
    size_t word_count;
    struct sh_redir *redirs;
};

struct sh_var {
    char *name;
    char *value;
    bool exported;
    bool has_value;
    struct sh_var *next;
};

struct sh_jobs;

struct sh_state {
    struct sh_var *vars;
    struct sh_jobs *jobs;
    const char *command_line;
    size_t command_begin;
    size_t command_end;
    bool exit_warning;
    bool exec_in_place;
    int last_status;
    bool interactive;
    bool exit_requested;
    pid_t last_pid;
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
void sh_var_unset(struct sh_state *state, const char *name);
char **sh_env_build(const struct sh_state *state);
void sh_env_free(char **envp);

char *sh_expand_word(const struct sh_state *state, const char *raw);
char *sh_command_text(const struct sh_state *state);
int sh_execute(struct sh_state *state, const struct sh_node *node);

bool sh_eval_stream(struct sh_state *state, FILE *input);
bool sh_eval_text(struct sh_state *state, const char *text);
const char *sh_substitution_end(const char *source);
const char *sh_procsub_end(const char *source);
char *sh_capture_expansion(const struct sh_state *state, const char **raw, int *status);
char *sh_capture_subshell(const struct sh_state *state, const char *source, int *status);

#endif
