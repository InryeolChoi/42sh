#include "arguments.h"
#include "alias.h"
#include "function.h"
#include "jobs.h"
#include "manual.h"
#include "options.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* What the operands of a command are. */
enum operand {
    FILES, DIRECTORIES, COMMANDS, VARIABLES, FUNCTIONS, ALIASES, JOBS, SET_OPTIONS,
    SIGNALS, SUBCOMMANDS, TARGETS, NONE
};

struct rule {
    const char *command;
    const char *options; /* Of a builtin, with spaces between. Null: see its manual. */
    enum operand operand;
};

static const struct rule rules[] = {
    {"alias", "-p", ALIASES}, {"bg", "", JOBS}, {"break", "", NONE},
    {"cd", "", DIRECTORIES}, {"command", "-p -v -V", COMMANDS}, {"continue", "", NONE}, {"echo", "-n", FILES},
    {"eval", "", COMMANDS}, {"exec", "", COMMANDS}, {"exit", "", NONE}, {"export", "-p", VARIABLES}, {"fc", "-e -l -n -r -s", NONE},
    {"fg", "", JOBS}, {"hash", "-r", COMMANDS}, {"jobs", "-l -p", JOBS},
    {"getopts", "", VARIABLES}, {"read", "-d -r", VARIABLES}, {"readonly", "-p", VARIABLES}, {"return", "", NONE}, {"set", "-- -C -a -b -e -f -h -m -n -o -u -v -x", FILES}, {"shift", "", NONE},
    {"test", "-b -c -d -e -eq -f -g -ge -gt -h -L -le -lt -n -ne -p -r -S -s -t -u -w -x -z", FILES},
    {"trap", "-p", SIGNALS}, {"type", "", COMMANDS}, {"unalias", "-a", ALIASES}, {"unset", "-f -v", VARIABLES},
    {"wait", "", JOBS}, {"pwd", "-L -P", NONE}, {"umask", "-S", NONE},
    {"ulimit", "-H -S -a -c -d -f -n -s -t -v", NONE}, {":", "", FILES},
    {"true", "", NONE}, {"false", "", NONE}, {"times", "", NONE},

    {"cargo", NULL, SUBCOMMANDS}, {"docker", NULL, SUBCOMMANDS}, {"env", NULL, COMMANDS},
    {"git", NULL, SUBCOMMANDS}, {"gmake", NULL, TARGETS}, {"kill", "-l -s", JOBS},
    {"make", NULL, TARGETS}, {"man", NULL, COMMANDS}, {"mkdir", NULL, DIRECTORIES},
    {"nice", NULL, COMMANDS}, {"nohup", NULL, COMMANDS}, {"npm", NULL, SUBCOMMANDS},
    {"printenv", NULL, VARIABLES}, {"rmdir", NULL, DIRECTORIES}, {"sudo", NULL, COMMANDS},
    {"time", NULL, COMMANDS}, {"which", NULL, COMMANDS}, {"xargs", NULL, COMMANDS},
};

/* The argument of an option, which decides more than the command does. */
static const struct {
    const char *command;
    const char *option;
    enum operand argument;
} option_rules[] = {
    {"fc", "-e", COMMANDS}, {"git", "-C", DIRECTORIES}, {"gmake", "-C", DIRECTORIES},
    {"gmake", "-f", FILES}, {"kill", "-s", SIGNALS}, {"make", "-C", DIRECTORIES},
    {"make", "-f", FILES}, {"set", "+o", SET_OPTIONS}, {"set", "-o", SET_OPTIONS},
    {"unset", "-f", FUNCTIONS},
};

static const char *const signals[] = {
    "ABRT", "ALRM", "BUS", "CHLD", "CONT", "FPE", "HUP", "ILL", "INT", "KILL", "PIPE",
    "QUIT", "SEGV", "STOP", "TERM", "TSTP", "TTIN", "TTOU", "USR1", "USR2", "URG", NULL,
};

bool sh_argument_runs_command(const char *command)
{
    static const char *const names[] = {
        "command", "env", "exec", "nice", "nohup", "sudo", "time", "xargs", NULL,
    };

    for (size_t i = 0; names[i]; i++) {
        if (strcmp(command, names[i]) == 0)
            return true;
    }
    return false;
}

static const struct rule *find_rule(const char *command)
{
    for (size_t i = 0; i < sizeof rules / sizeof *rules; i++) {
        if (strcmp(rules[i].command, command) == 0)
            return &rules[i];
    }
    return NULL;
}

static void add_listed_options(struct sh_candidates *list, const char *options,
    const char *prefix)
{
    while (*options) {
        size_t length = strcspn(options, " ");
        char *option = strndup(options, length);

        if (!option)
            return;
        if (sh_starts_with(option, prefix))
            sh_candidates_add(list, option, "");
        free(option);
        options += length + (options[length] == ' ');
    }
}

/* By number, or by name if a letter is typed. */
static void add_jobs(struct sh_candidates *list, const struct sh_jobs *jobs,
    const char *prefix)
{
    for (const struct sh_job *job = jobs ? jobs->first : NULL; job; job = job->next) {
        char number[32];

        snprintf(number, sizeof number, "%%%d", job->id);
        if (sh_starts_with(number, prefix)) {
            sh_candidates_add(list, number, "");
        } else if (*prefix == '%') {
            char *name = strndup(job->command, strcspn(job->command, " \t\n;&|<>()"));

            if (name && prefix[1] && sh_starts_with(name, prefix + 1)) {
                struct sh_text word = {0};

                sh_text_append(&word, "%", 1);
                sh_text_append(&word, name, strlen(name));
                if (!word.failed)
                    sh_candidates_add(list, word.data, "");
                free(word.data);
            }
            free(name);
        }
    }
}

/* The targets in one line of a makefile, if it is a rule. */
static void add_rule_targets(struct sh_candidates *list, char *line, const char *prefix)
{
    char *colon = strchr(line, ':');
    char *rest = NULL;

    if (*line == '\t' || !colon || colon[strspn(colon, ":")] == '='
        || strcspn(line, "=#") < (size_t)(colon - line))
        return;
    *colon = '\0';
    for (char *name = strtok_r(line, " \t", &rest); name; name = strtok_r(NULL, " \t", &rest)) {
        /* Not a pattern, a variable or something like .PHONY. */
        if (!strpbrk(name, "%$()") && (*name != '.' || strchr(name, '/'))
            && sh_starts_with(name, prefix))
            sh_candidates_add(list, name, "");
    }
}

static void add_targets(struct sh_candidates *list, const char *prefix)
{
    static const char *const names[] = {"GNUmakefile", "makefile", "Makefile"};
    FILE *file = NULL;
    char *line = NULL;
    size_t capacity = 0;
    bool continued = false;

    for (size_t i = 0; !file && i < sizeof names / sizeof *names; i++) {
        struct stat info;

        /* To open a pipe that nobody writes to would take for ever. */
        if (stat(names[i], &info) == 0 && S_ISREG(info.st_mode))
            file = fopen(names[i], "re");
    }
    if (!file)
        return;
    while (getline(&line, &capacity, file) >= 0) {
        size_t length = strcspn(line, "\n");
        bool goes_on = length > 0 && line[length - 1] == '\\';

        line[length] = '\0';
        if (!continued)
            add_rule_targets(list, line, prefix);
        continued = goes_on;
    }
    free(line);
    fclose(file);
}

static void add_names(struct sh_candidates *list, const char *(*name_at)(size_t),
    const char *prefix)
{
    const char *name;

    for (size_t i = 0; (name = name_at(i)) != NULL; i++) {
        if (sh_starts_with(name, prefix))
            sh_candidates_add(list, name, "");
    }
}

static enum sh_argument_kind add_operands(const struct sh_state *state, enum operand operand,
    const struct sh_argument *argument, struct sh_candidates *list)
{
    const char *word = argument->word;

    switch (operand) {
    case FILES:
        return SH_ARGUMENT_FILE;
    case DIRECTORIES:
        return SH_ARGUMENT_DIRECTORY;
    case COMMANDS:
        return SH_ARGUMENT_COMMAND;
    case VARIABLES:
        for (const struct sh_var *var = state->vars; var; var = var->next) {
            if (sh_starts_with(var->name, word))
                sh_candidates_add(list, var->name, "");
        }
        break;
    case FUNCTIONS:
        add_names(list, sh_function_name, word);
        break;
    case ALIASES:
        add_names(list, sh_alias_name, word);
        break;
    case JOBS:
        add_jobs(list, state->jobs, word);
        break;
    case SET_OPTIONS:
        for (size_t i = 0; sh_option_name(i); i++)
            sh_candidates_add_matching(list, (const char *const[]){sh_option_name(i), NULL}, word);
        break;
    case SIGNALS:
        sh_candidates_add_matching(list, signals, word);
        break;
    case SUBCOMMANDS:
        if (!argument->operand)
            sh_manual_subcommands(state, argument->command, word, list);
        if (list->count == 0)
            return SH_ARGUMENT_FILE;
        break;
    case TARGETS:
        add_targets(list, word);
        if (list->count == 0)
            return SH_ARGUMENT_FILE;
        break;
    case NONE:
        break;
    }
    return SH_ARGUMENT_LISTED;
}

/* What the word before asks for. False if that is nothing special. */
static bool find_option_rule(const struct sh_argument *argument, enum operand *operand)
{
    if (!argument->previous || argument->options_ended)
        return false;
    for (size_t i = 0; i < sizeof option_rules / sizeof *option_rules; i++) {
        if (strcmp(option_rules[i].command, argument->command) == 0
            && strcmp(option_rules[i].option, argument->previous) == 0) {
            *operand = option_rules[i].argument;
            return true;
        }
    }
    return false;
}

enum sh_argument_kind sh_argument_complete(const struct sh_state *state,
    const struct sh_argument *argument, struct sh_candidates *list)
{
    const struct rule *rule = find_rule(argument->command);
    enum operand operand = rule ? rule->operand : FILES;

    if (find_option_rule(argument, &operand))
        return add_operands(state, operand, argument, list);
    if (*argument->word == '-' && !argument->options_ended) {
        if (rule && rule->options)
            add_listed_options(list, rule->options, argument->word);
        else
            sh_manual_options(state, argument->command, argument->operand,
                argument->word, list);
        if (list->count > 0)
            return SH_ARGUMENT_LISTED;
        /* An operand can begin like this, too. */
    }
    /* The other form of the option that completion helps with. */
    if (strcmp(argument->command, "set") == 0 && *argument->word == '+') {
        sh_candidates_add_matching(list, (const char *const[]){"+o", NULL}, argument->word);
        return SH_ARGUMENT_LISTED;
    }
    return add_operands(state, operand, argument, list);
}
