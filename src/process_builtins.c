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

static int diagnostic(const char *name, const char *message)
{
    fprintf(stderr, "42sh: %s: %s\n", name, message);
    return 1;
}

/* Output goes straight to the descriptor, not through stdio, so that a failed
   write does not stay in a buffer and spoil later redirections. */
static bool emit(const char *format, ...)
{
    va_list args;
    int written;

    va_start(args, format);
    written = vdprintf(STDOUT_FILENO, format, args);
    va_end(args);
    return written >= 0;
}

static mode_t class_shift(char who)
{
    return who == 'u' ? 6 : who == 'g' ? 3 : 0;
}

static mode_t class_bits(char who)
{
    switch (who) {
    case 'u': return 0700;
    case 'g': return 0070;
    case 'o': return 0007;
    default: return 0777;
    }
}

/* Apply one symbolic clause such as "u=rwx", "g+w" or "o=u" to the
   permissions that the mask allows. Returns false if the clause is malformed. */
static bool apply_clause(mode_t *allowed, mode_t original, const char *clause)
{
    mode_t who = 0;
    mode_t bits = 0;
    const char *p = clause;
    char op;

    while (*p && strchr("ugoa", *p)) {
        who |= class_bits(*p);
        p++;
    }
    if (who == 0)
        who = 0777;
    if (!*p || !strchr("+-=", *p))
        return false;
    op = *p++;
    if (*p && strchr("ugo", *p) && p[1] == '\0') {
        /* Copy the permissions that another class had before this mode. */
        mode_t source = (original >> class_shift(*p)) & 7;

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

static bool symbolic_mask(const char *text, mode_t *mask)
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
        ok = apply_clause(&allowed, original, clause);
        clause = comma;
    }
    free(copy);
    if (ok)
        *mask = ~allowed & 0777;
    return ok;
}

static bool octal_mask(const char *text, mode_t *mask)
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

/* The permissions of one class as the letters r, w and x. */
static const char *class_letters(mode_t allowed, mode_t shift)
{
    static const char *const names[] = {"", "x", "w", "wx", "r", "rx", "rw", "rwx"};

    return names[(allowed >> shift) & 7];
}

static bool print_symbolic(mode_t mask)
{
    mode_t allowed = ~mask & 0777;

    return emit("u=%s,g=%s,o=%s\n", class_letters(allowed, 6),
        class_letters(allowed, 3), class_letters(allowed, 0));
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
            return print_symbolic(mask) ? 0 : 1;
        return emit("%04o\n", (unsigned)mask) ? 0 : 1;
    }
    if (octal_mask(argv[i], &mask) || symbolic_mask(argv[i], &mask)) {
        umask(mask);
        return 0;
    }
    return diagnostic("umask", "invalid mode");
}

/* A resource that ulimit can report or change, with the unit of its values. */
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

static bool print_value(rlim_t value, unsigned long scale)
{
    if (value == RLIM_INFINITY)
        return emit("unlimited\n");
    return emit("%llu\n", (unsigned long long)(value / scale));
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

int sh_ulimit_builtin(char *const argv[])
{
    const struct limit_info *selected = find_limit('f');
    bool hard = false;
    bool soft = false;
    bool all = false;
    size_t i = 1;
    struct rlimit current;
    rlim_t value;

    while (argv[i] && argv[i][0] == '-' && argv[i][1]) {
        if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        }
        for (size_t j = 1; argv[i][j]; j++) {
            char option = argv[i][j];

            if (option == 'H')
                hard = true;
            else if (option == 'S')
                soft = true;
            else if (option == 'a')
                all = true;
            else if (find_limit(option))
                selected = find_limit(option);
            else {
                fputs("42sh: ulimit: usage: ulimit [-HSa] [-cdfnstv] [limit]\n", stderr);
                return 2;
            }
        }
        i++;
    }
    if (argv[i] && argv[i + 1]) {
        fputs("42sh: ulimit: too many arguments\n", stderr);
        return 2;
    }
    if (all) {
        for (size_t k = 0; k < sizeof(limits) / sizeof(limits[0]); k++) {
            if (getrlimit(limits[k].resource, &current) != 0)
                return diagnostic("ulimit", strerror(errno));
            bool ok = *limits[k].unit
                ? emit("%-27s (%s, -%c) ", limits[k].name, limits[k].unit, limits[k].option)
                : emit("%-27s (-%c) ", limits[k].name, limits[k].option);

            if (!ok || !print_value(hard ? current.rlim_max : current.rlim_cur,
                    limits[k].scale))
                return 1;
        }
        return 0;
    }
    if (getrlimit(selected->resource, &current) != 0)
        return diagnostic("ulimit", strerror(errno));
    if (!argv[i]) {
        return print_value(hard ? current.rlim_max : current.rlim_cur, selected->scale) ? 0 : 1;
    }
    if (!parse_limit(argv[i], selected->scale, &value))
        return diagnostic("ulimit", "invalid limit");
    if (!hard && !soft) {
        hard = true;
        soft = true;
    }
    if (hard)
        current.rlim_max = value;
    if (soft)
        current.rlim_cur = value;
    if (setrlimit(selected->resource, &current) != 0)
        return diagnostic("ulimit", strerror(errno));
    return 0;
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
        return diagnostic("times", strerror(errno));
    values[0] = (double)times_now.tms_utime / ticks;
    values[1] = (double)times_now.tms_stime / ticks;
    values[2] = (double)times_now.tms_cutime / ticks;
    values[3] = (double)times_now.tms_cstime / ticks;
    for (int line = 0; line < 2; line++) {
        for (int column = 0; column < 2; column++) {
            double seconds = values[line * 2 + column];
            long minutes = (long)(seconds / 60);

            if (!emit("%s%ldm%.3fs", column ? " " : "", minutes,
                    seconds - (double)minutes * 60))
                return 1;
        }
        if (!emit("\n"))
            return 1;
    }
    return 0;
}
