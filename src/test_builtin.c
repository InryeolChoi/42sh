#include "test_builtin.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static bool read_integer(const char *text, intmax_t *value)
{
    char *end;

    errno = 0;
    *value = strtoimax(text, &end, 10);
    if (end == text || errno == ERANGE)
        return false;
    while (isspace((unsigned char)*end))
        end++;
    return *end == '\0';
}

static int test_file(char op, const char *operand)
{
    struct stat info;

    if (op == 'r')
        return access(operand, R_OK) != 0;
    if (op == 'w')
        return access(operand, W_OK) != 0;
    if (op == 'x')
        return access(operand, X_OK) != 0;
    if (op == 'L' || op == 'h')
        return lstat(operand, &info) != 0 || !S_ISLNK(info.st_mode);
    if (stat(operand, &info) != 0)
        return 1;
    switch (op) {
    case 'b': return !S_ISBLK(info.st_mode);
    case 'c': return !S_ISCHR(info.st_mode);
    case 'd': return !S_ISDIR(info.st_mode);
    case 'e': return 0;
    case 'f': return !S_ISREG(info.st_mode);
    case 'g': return !(info.st_mode & S_ISGID);
    case 'p': return !S_ISFIFO(info.st_mode);
    case 'S': return !S_ISSOCK(info.st_mode);
    case 's': return info.st_size == 0;
    case 'u': return !(info.st_mode & S_ISUID);
    default: return 2;
    }
}

static int test_one_operand(const char *op, const char *operand)
{
    intmax_t fd;

    if (op[0] != '-' || !op[1] || op[2] || !strchr("bcdefghLnprSstuwxz", op[1]))
        return 2;
    if (op[1] == 'z')
        return *operand != '\0';
    if (op[1] == 'n')
        return *operand == '\0';
    if (op[1] == 't') {
        if (!read_integer(operand, &fd))
            return 2;
        return fd < 0 || fd > INT_MAX || !isatty((int)fd);
    }
    return test_file(op[1], operand);
}

static bool is_modified_later(const struct stat *later, const struct stat *earlier)
{
#ifdef __APPLE__
    long later_part = later->st_mtimensec;
    long earlier_part = earlier->st_mtimensec;
#else
    long later_part = later->st_mtim.tv_nsec;
    long earlier_part = earlier->st_mtim.tv_nsec;
#endif

    if (later->st_mtime != earlier->st_mtime)
        return later->st_mtime > earlier->st_mtime;
    return later_part > earlier_part;
}

static int test_two_files(const char *left, const char *op, const char *right)
{
    struct stat left_info;
    struct stat right_info;
    bool has_left = stat(left, &left_info) == 0;
    bool has_right = stat(right, &right_info) == 0;

    if (strcmp(op, "-ef") == 0)
        return !(has_left && has_right && left_info.st_dev == right_info.st_dev
            && left_info.st_ino == right_info.st_ino);
    if (strcmp(op, "-nt") == 0)
        return !(has_left && (!has_right || is_modified_later(&left_info, &right_info)));
    return !(has_right && (!has_left || is_modified_later(&right_info, &left_info)));
}

static int test_two_operands(const char *left, const char *op, const char *right)
{
    intmax_t a;
    intmax_t b;

    if (strcmp(op, "=") == 0)
        return strcmp(left, right) != 0;
    if (strcmp(op, "!=") == 0)
        return strcmp(left, right) == 0;
    if (strcmp(op, "<") == 0)
        return strcoll(left, right) >= 0;
    if (strcmp(op, ">") == 0)
        return strcoll(left, right) <= 0;
    if (strcmp(op, "-ef") == 0 || strcmp(op, "-nt") == 0 || strcmp(op, "-ot") == 0)
        return test_two_files(left, op, right);
    if (!read_integer(left, &a) || !read_integer(right, &b))
        return 2;
    if (strcmp(op, "-eq") == 0)
        return a != b;
    if (strcmp(op, "-ne") == 0)
        return a == b;
    if (strcmp(op, "-gt") == 0)
        return a <= b;
    if (strcmp(op, "-ge") == 0)
        return a < b;
    if (strcmp(op, "-lt") == 0)
        return a >= b;
    if (strcmp(op, "-le") == 0)
        return a > b;
    return 2;
}

static bool is_binary_operator(const char *op)
{
    static const char *const operators[] = {
        "=", "!=", "<", ">", "-eq", "-ne", "-gt", "-ge", "-lt", "-le", "-ef", "-nt", "-ot",
    };

    for (size_t i = 0; i < sizeof(operators) / sizeof(operators[0]); i++) {
        if (strcmp(operators[i], op) == 0)
            return true;
    }
    return false;
}

static int evaluate_test(char *const operands[], size_t count)
{
    bool negate = false;
    int status;

    while (count > 1 && strcmp(operands[0], "!") == 0
        && !(count == 3 && is_binary_operator(operands[1]))) {
        operands++;
        count--;
        negate = !negate;
    }
    if (count == 0)
        status = 1;
    else if (count == 1)
        status = operands[0][0] == '\0';
    else if (count == 2)
        status = test_one_operand(operands[0], operands[1]);
    else if (count == 3)
        status = test_two_operands(operands[0], operands[1], operands[2]);
    else
        status = 2;
    if (negate && status < 2)
        return !status;
    return status;
}

int sh_test_builtin(char *const argv[])
{
    size_t count = 0;
    int status;

    while (argv[count + 1])
        count++;
    status = evaluate_test(argv + 1, count);
    if (status == 2)
        fputs("42sh: test: invalid expression\n", stderr);
    return status;
}
