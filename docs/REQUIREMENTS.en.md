[한국어](REQUIREMENTS.md)

# Subject v5.0 traceability

Numbers reference printed pages. Mark a row complete only after independent end-to-end verification on the integrated revision.

| ID | Page | Requirement | Evidence planned |
| --- | --- | --- | --- |
| M01 | 9–10 | 42sh executable, incremental Makefile, allowed dependencies, no crashes/leaks | no-op rebuild, sanitizers, terminal restoration |
| M02 | 11 | Prompt, PATH and argv, whitespace, full line editing | Bash subset and PTY |
| M03 | 11–12 | Ordered >, >>, <, <<, >&, <&, descriptor aggregation | file and FD differential cases |
| M04 | 11–12 | Pipe, semicolon, && and \|\| precedence | status and observable execution |
| M05 | 11,13 | cd, echo, exit, type and required options | option/error matrix and process state |
| M06 | 13 | Internal assignment, export, set, unset and command-local environment | scope and child environment |
| M07 | 13 | Parameter and previous-status expansion | braced parameter and ${?} |
| M08 | 13 | jobs, fg, bg and & | PTY stop/continue/foreground |
| M09 | 13 | Signals and POSIX builtin options where applicable | signal/option matrix |
| D01 | 14 | Quote and backslash inhibitors | lexical and expansion tests |
| D02 | 14 | Globbing incl. ranges, negation and escapes | fixture files |
| D03 | 14 | Tilde, default/assign/error/alternate, length and prefix/suffix expansions | Bash subset differential |
| D04 | 14 | Subshell and brace group | state visibility and grammar |
| D05 | 14 | Command substitution | capture and trailing newline |
| D06 | 14–15 | Arithmetic with subject-listed operators | precedence and side effects |
| D07 | 15 | Process substitution both directions | FD ownership |
| D08 | 15 | History expansion, persistence, fc options, Ctrl-R | history-file scenarios and PTY |
| D09 | 15 | Contextual command/file/builtin/variable completion | PTY and context fixtures |
| D10 | 15 | Vi and Readline modes with listed keys, set -o | PTY keystroke matrix |
| D11 | 15 | alias and unalias | token-position behavior |
| D12 | 15 | Command hash and hash builtin | PATH/cache invalidation |
| D13 | 15 | test subject file/string/integer operators and lone operand | filesystem and comparison cases |
| B01 | 16 | Shell scripts incl. loops, branches, case and functions | grammar/evaluation fixtures |
| B02 | 16 | Argument completion for commands/builtins | PTY context fixtures |
| B03 | 16 | Full POSIX compliance | separate conformance inventory and results |

## Status on `main` (d238e96)

No row is marked complete. The acceptance audit (#9) was run on macOS on the #87 heads (M08, M09, leak and crash checks at `941d80d`, the same files as `7a3d22a`; M01–M07 at `9206790`) and was not rerun after #92. #9 was closed after the user checked the interactive behaviour. The POSIX audit (#17) is open.

- Mandatory M01–M09: implemented on `main` (#4–#8, #29, #31, #32, #57, #60, #62, #63, #65). Audit #9, macOS, PTY, compared with `bash` 5.3 `--posix`:
  - M01–M08: passed in the cases checked. Known limit in M02: after `^Z`, `stty` changes, `fg`, then a normal exit, the shell restores the settings from the stop (Bash does not).
  - M09: signals passed, except the first `^C` in some fast loops (#86, closed as not planned: Bash does the same).
  - M09 built-in options: passed for 101 cases compared with `bash --posix`. Not every option combination was checked.
  - The defects found in M01, M02 and M08 by the earlier audit were fixed by #79 (#76, #77, #78) and #81 (#80).
- D01–D13: implemented on `main` (#10–#12, #13, #14, #24, #26, #30, #33, #35, #37, #42, #56, #59, #61, #64, #68). Passed in the audit's cases (macOS). Check SHA `41978c9` (original run); D01–D07, D11–D13 rechecked at `9206790`; D08–D10 rechecked at `941d80d` (same output as `41978c9` except process IDs).
- B01 (scripts): implemented on `main` (#44, #15 closed). Passed in the audit's cases (macOS). Check SHA `41978c9`, rechecked at `9206790`.
- B02 (argument completion): implemented on `main` (#49, #16 closed). Passed for representative cases (macOS). Check SHA `41978c9`, rechecked at `941d80d`. `kill -TE<Tab>` does not complete.
- B03 (full POSIX compliance): not confirmed. [POSIX.md](POSIX.en.md) records the cases run, the known differences and what was not verified. Not complete.
- Linux: `make test`, `make test-fds`, `make test-pty`, `make sanitize` and a valgrind leak check passed on Linux aarch64 at `3070863`. Terminal types other than xterm and dumb are not confirmed.
