#include "sysbuiltins.h"

#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/times.h>
#include <sys/types.h>
#include <unistd.h>

static int print_error(const char *name, const char *message)
{
    fprintf(stderr, "42sh: %s: %s\n", name, message);
    return 1;
}

static bool write_formatted(const char *format, ...)
{
    va_list args;
    int written;

    va_start(args, format);
    written = vdprintf(STDOUT_FILENO, format, args);
    va_end(args);
    return written >= 0;
}

static mode_t permission_class_shift(char who)
{
    if (who == 'u')
        return 6;
    if (who == 'g')
        return 3;
    return 0;
}

static mode_t permission_class_bits(char who)
{
    switch (who) {
    case 'u': return 0700;
    case 'g': return 0070;
    case 'o': return 0007;
    default: return 0777;
    }
}

static bool apply_symbolic_clause(mode_t *allowed, mode_t original, const char *clause)
{
    mode_t who = 0;
    mode_t bits = 0;
    const char *p = clause;
    char op;

    while (*p && strchr("ugoa", *p)) {
        who |= permission_class_bits(*p);
        p++;
    }
    if (who == 0)
        who = 0777;
    if (!*p || !strchr("+-=", *p))
        return false;
    op = *p++;
    if (*p && strchr("ugo", *p) && p[1] == '\0') {
        mode_t source = (original >> permission_class_shift(*p)) & 7;

        bits = source * 0111 & who;
    } else {
        mode_t triple = 0;

        for (; *p; p++) {
            if (*p == 'r')
                triple |= 4;
            else if (*p == 'w')
                triple |= 2;
            else if (*p == 'x')
                triple |= 1;
            else
                return false;
        }
        bits = triple * 0111 & who;
    }
    if (op == '=')
        *allowed = (*allowed & ~who) | bits;
    else if (op == '+')
        *allowed |= bits;
    else
        *allowed &= ~bits;
    return true;
}

static bool parse_symbolic_mask(const char *text, mode_t *mask)
{
    mode_t original = ~*mask & 0777;
    mode_t allowed = original;
    char *copy = strdup(text);
    char *clause;
    bool ok = copy != NULL;

    for (clause = copy; ok && clause; ) {
        char *comma = strchr(clause, ',');

        if (comma)
            *comma++ = '\0';
        ok = apply_symbolic_clause(&allowed, original, clause);
        clause = comma;
    }
    free(copy);
    if (ok)
        *mask = ~allowed & 0777;
    return ok;
}

static bool parse_octal_mask(const char *text, mode_t *mask)
{
    unsigned long value = 0;

    if (!*text)
        return false;
    for (const char *p = text; *p; p++) {
        if (*p < '0' || *p > '7')
            return false;
        value = value * 8 + (unsigned long)(*p - '0');
        if (value > 0777)
            return false;
    }
    *mask = (mode_t)value;
    return true;
}

static const char *permission_letters(mode_t allowed, mode_t shift)
{
    static const char *const names[] = {"", "x", "w", "wx", "r", "rx", "rw", "rwx"};

    return names[(allowed >> shift) & 7];
}

static bool print_symbolic_mask(mode_t mask)
{
    mode_t allowed = ~mask & 0777;

    return write_formatted("u=%s,g=%s,o=%s\n", permission_letters(allowed, 6),
        permission_letters(allowed, 3), permission_letters(allowed, 0));
}

int sh_umask_builtin(char *const argv[])
{
    bool symbolic_output = false;
    size_t i = 1;
    mode_t mask;

    while (argv[i] && argv[i][0] == '-' && argv[i][1]) {
        if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        }
        for (size_t j = 1; argv[i][j]; j++) {
            if (argv[i][j] == 'S')
                symbolic_output = true;
            else if (argv[i][j] != 'p') {
                fputs("42sh: umask: usage: umask [-S] [mode]\n", stderr);
                return 2;
            }
        }
        i++;
    }
    if (argv[i] && argv[i + 1]) {
        fputs("42sh: umask: too many arguments\n", stderr);
        return 2;
    }
    mask = umask(0);
    umask(mask);
    if (!argv[i]) {
        if (symbolic_output)
            return !print_symbolic_mask(mask);
        return !write_formatted("%04o\n", (unsigned)mask);
    }
    if (parse_octal_mask(argv[i], &mask) || parse_symbolic_mask(argv[i], &mask)) {
        umask(mask);
        return 0;
    }
    return print_error("umask", "invalid mode");
}

struct limit_info {
    char option;
    int resource;
    const char *name;
    const char *unit;
    unsigned long scale;
};

static const struct limit_info limits[] = {
    {'c', RLIMIT_CORE, "core file size", "blocks", 512},
    {'d', RLIMIT_DATA, "data seg size", "kbytes", 1024},
    {'f', RLIMIT_FSIZE, "file size", "blocks", 512},
    {'n', RLIMIT_NOFILE, "open files", "", 1},
    {'s', RLIMIT_STACK, "stack size", "kbytes", 1024},
    {'t', RLIMIT_CPU, "cpu time", "seconds", 1},
#ifdef RLIMIT_AS
    {'v', RLIMIT_AS, "virtual memory", "kbytes", 1024},
#endif
};

static const struct limit_info *find_limit(char option)
{
    for (size_t i = 0; i < sizeof(limits) / sizeof(limits[0]); i++) {
        if (limits[i].option == option)
            return &limits[i];
    }
    return NULL;
}

static bool print_limit_value(rlim_t value, unsigned long scale)
{
    if (value == RLIM_INFINITY)
        return write_formatted("unlimited\n");
    return write_formatted("%llu\n", (unsigned long long)(value / scale));
}

static bool parse_limit(const char *text, rlim_t scale, rlim_t *value)
{
    unsigned long long number = 0;

    if (strcmp(text, "unlimited") == 0) {
        *value = RLIM_INFINITY;
        return true;
    }
    if (!*text)
        return false;
    for (const char *p = text; *p; p++) {
        if (*p < '0' || *p > '9')
            return false;
        if (number > (unsigned long long)(RLIM_INFINITY / 10))
            return false;
        number = number * 10 + (unsigned long long)(*p - '0');
    }
    if (number > RLIM_INFINITY / scale)
        return false;
    *value = (rlim_t)number * scale;
    return true;
}

struct limit_options {
    const struct limit_info *selected;
    bool hard;
    bool soft;
    bool all;
    size_t operand;
};

static bool take_limit_option(struct limit_options *options, char option)
{
    if (option == 'H')
        options->hard = true;
    else if (option == 'S')
        options->soft = true;
    else if (option == 'a')
        options->all = true;
    else if (find_limit(option))
        options->selected = find_limit(option);
    else
        return false;
    return true;
}

static bool parse_limit_options(char *const argv[], struct limit_options *options)
{
    size_t i = 1;

    for (; argv[i] && argv[i][0] == '-' && argv[i][1]; i++) {
        if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        }
        for (size_t j = 1; argv[i][j]; j++) {
            if (!take_limit_option(options, argv[i][j])) {
                fputs("42sh: ulimit: usage: ulimit [-HSa] [-cdfnstv] [limit]\n", stderr);
                return false;
            }
        }
    }
    if (argv[i] && argv[i + 1]) {
        fputs("42sh: ulimit: too many arguments\n", stderr);
        return false;
    }
    options->operand = i;
    return true;
}

static int print_limit(const struct limit_info *limit, bool hard)
{
    struct rlimit current;

    if (getrlimit(limit->resource, &current) != 0)
        return print_error("ulimit", strerror(errno));
    if (hard)
        return !print_limit_value(current.rlim_max, limit->scale);
    return !print_limit_value(current.rlim_cur, limit->scale);
}

static int print_all_limits(bool hard)
{
    for (size_t i = 0; i < sizeof limits / sizeof *limits; i++) {
        const struct limit_info *limit = &limits[i];
        bool ok;

        if (*limit->unit)
            ok = write_formatted("%-27s (%s, -%c) ", limit->name, limit->unit, limit->option);
        else
            ok = write_formatted("%-27s (-%c) ", limit->name, limit->option);
        if (!ok || print_limit(limit, hard) != 0)
            return 1;
    }
    return 0;
}

static int change_limit(const struct limit_options *options, const char *text)
{
    const struct limit_info *limit = options->selected;
    struct rlimit current;
    rlim_t value;

    if (getrlimit(limit->resource, &current) != 0)
        return print_error("ulimit", strerror(errno));
    if (!parse_limit(text, limit->scale, &value))
        return print_error("ulimit", "invalid limit");
    if (options->hard || !options->soft)
        current.rlim_max = value;
    if (options->soft || !options->hard)
        current.rlim_cur = value;
    if (setrlimit(limit->resource, &current) != 0)
        return print_error("ulimit", strerror(errno));
    return 0;
}

int sh_ulimit_builtin(char *const argv[])
{
    struct limit_options options = {.selected = find_limit('f')};

    if (!parse_limit_options(argv, &options))
        return 2;
    if (options.all)
        return print_all_limits(options.hard);
    if (!argv[options.operand])
        return print_limit(options.selected, options.hard);
    return change_limit(&options, argv[options.operand]);
}

int sh_times_builtin(char *const argv[])
{
    struct tms times_now;
    double ticks = (double)sysconf(_SC_CLK_TCK);
    double values[4];
    clock_t result;

    (void)argv;
    result = times(&times_now);
    if (result == (clock_t)-1)
        return print_error("times", strerror(errno));
    values[0] = (double)times_now.tms_utime / ticks;
    values[1] = (double)times_now.tms_stime / ticks;
    values[2] = (double)times_now.tms_cutime / ticks;
    values[3] = (double)times_now.tms_cstime / ticks;
    for (int line = 0; line < 2; line++) {
        for (int column = 0; column < 2; column++) {
            double seconds = values[line * 2 + column];
            long minutes = (long)(seconds / 60);

            if (!write_formatted("%s%ldm%.3fs", column ? " " : "", minutes,
                    seconds - (double)minutes * 60))
                return 1;
        }
        if (!write_formatted("\n"))
            return 1;
    }
    return 0;
}
