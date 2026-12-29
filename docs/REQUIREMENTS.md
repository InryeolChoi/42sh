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

## Status on `main` (7a3d22a)

No row is marked complete. The final acceptance audit (#9) is being rerun on the integrated revision and has not finished, and the POSIX conformance audit (#17) is open.

- Mandatory M01–M09: implemented on `main` (#4–#8, #29, #31, #32, #57, #60, #62, #63, #65). The audit in #9 found defects in M01, M02 and M08; these are fixed on `main` by #79 (#76, #77, #78) and #81 (#80). #9 still has to be rerun. Not complete.
- D01–D13: implemented on `main` (#10–#12, #13, #14, #24, #26, #30, #33, #35, #37, #42, #56, #59, #61, #64, #68). Pending the audit in #9.
- B01 (scripts): implemented on `main` (#44, #15 closed). Pending the audit in #9.
- B02 (argument completion): implemented on `main` (#49, #16 closed). Pending the audit in #9.
- B03 (full POSIX compliance): only partly checked and not yet confirmed by #9. Items found missing or differing are in #17, with the rest of the POSIX work merged in #62, #63, #65, #68, #69, #71, #73, #79, #81 and #85. #87 is merged and partly resolves the Ctrl-C loss in #86, which stays open. The remaining known gaps are #74, #86 and #88. Not complete.
- Not yet confirmed by #9: Linux interactive behaviour and the Linux leak check.
