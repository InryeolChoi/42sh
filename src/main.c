#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        puts("42sh (development)");
        return 0;
    }
    fputs("42sh: command execution is not available yet\n", stderr);
    return 2;
}
