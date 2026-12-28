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
