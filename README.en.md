[한국어](README.md)

# 42sh

A UNIX shell written from scratch in C for the 42 `42sh` subject (v5.0). No code is taken from other shells. POSIX is the behaviour baseline and Bash is used for comparison.

## Build and run

You need a C11 compiler, `make` and readline.

| System | Install readline |
| --- | --- |
| macOS | `brew install readline` |
| Ubuntu | `sudo apt-get install libreadline-dev` |

```sh
make
./42sh
./42sh -c 'echo "$0 $1"' name arg
./42sh script.sh
```

`make clean`, `make fclean` and `make re` are also available.

## Features

- **Basics:** prompt, `PATH` lookup, line editing, redirections (`>` `>>` `<` `<<` `>&` `<&`), pipes, `;` `&&` `||`, shell and environment variables, `${?}`
- **Job control and signals:** `&`, `jobs`, `fg`, `bg`, `wait`, `kill`, `trap`
- **Expansions:** quoting, globbing, tilde, parameter expansion, command substitution, arithmetic expansion, process substitution
- **Interactive use:** history (`!!` `!n` `!word`, `fc`, Ctrl-R), contextual completion, vi/emacs editing modes, aliases, command hashing
- **Scripting:** `if`, `while`, `until`, `for`, `case`, functions, subshells and groups
- **Built-ins:** `.` `:` `alias` `bg` `break` `cd` `command` `continue` `echo` `eval` `exec` `exit` `export` `false` `fc` `fg` `getopts` `hash` `jobs` `kill` `pwd` `read` `readonly` `return` `set` `shift` `test` `times` `trap` `true` `type` `ulimit` `umask` `unalias` `unset` `wait`

## Tests

```sh
make test        # unit tests and shell script tests
make sanitize    # make test with AddressSanitizer and UBSan
make test-fds    # file descriptor tests (needs python3)
make test-pty    # interactive tests on a pseudo terminal (needs python3)
```

GitHub Actions runs these tests on Ubuntu and macOS.

## Known limits

- Full POSIX conformance has not been verified.
- On Linux only the automated tests have run: no manual interactive check and no memory leak check.
- Other problems are listed in the [issues](https://github.com/InryeolChoi/42sh/issues).

## Documents

[Wiki](https://github.com/InryeolChoi/42sh/wiki) · [PRD](docs/PRD.md) · [Requirements](docs/REQUIREMENTS.md) · [Architecture](docs/ARCHITECTURE.md) · [Progress](PROGRESS.md)
