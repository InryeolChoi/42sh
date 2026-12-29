# Progress

This ledger tracks coverage by requirement row, as of `main` at `7a3d22a`. A merged PR or a closed Issue does not by itself complete a subject category. The final acceptance audit in Issue #9 was rerun on the #87 heads: M08, M09, leak and crash checks at `941d80d` (same files as `7a3d22a`); M01–M07 at `9206790`. Its results are recorded below with their limits. The POSIX conformance audit in #17 is open, and B03 is not yet confirmed.

Status key:
- **Passed (macOS)**: the checks listed in the audit passed on macOS. Linux was not checked, so this is not a complete pass.
- **Known limit**: a limit found by the audit, recorded with the Issue that tracks it.
- **Not confirmed**: not checked, or not checked to the requirement.

| Part | Row | Audit result (#9, macOS) |
| --- | --- | --- |
| Mandatory | M01 (executable, Makefile, no crashes or leaks) | Passed (macOS). Leak check on macOS only; Linux and valgrind not confirmed. |
| Mandatory | M02 (prompt, PATH, full line editing) | Passed (macOS). Known limit: after `^Z`, `stty` changes, `fg`, then a normal exit, the shell restores the settings from the stop. Bash does not do this. |
| Mandatory | M03 (redirections) | Passed (macOS). `>&file` is not supported; POSIX does not specify it. |
| Mandatory | M04 (pipes, lists, precedence) | Passed (macOS). |
| Mandatory | M05 (cd, echo, exit, type) | Passed (macOS). Differences are in output format or implementation-defined behaviour. |
| Mandatory | M06 (variables, environment) | Passed (macOS). |
| Mandatory | M07 (`${}`, `${?}`) | Passed (macOS). |
| Mandatory | M08 (jobs, fg, bg, `&`) | Passed (macOS). The notification output format differs from Bash. |
| Mandatory | M09 (signals) | Passed (macOS), except the first Ctrl-C in a fast loop. Known limit: #86 (the first `^C` does not stop some fast loops; a second one does). Bash comparison for this case not confirmed. |
| Mandatory | M09 (built-in options, POSIX) | Passed for the cases tested: options and output in 101 cases compared with `bash --posix`. Not every option combination was checked. |
| Modular | D01–D13 | Passed (macOS) in the audit's cases. The cases were run at `41978c9`; D01–D07, D11–D13 and B01 were rechecked at `9206790`, and D08–D10 and B02 at `941d80d` (same output as `41978c9` except for process IDs). D10 covers the listed keys; some vi key combinations were checked for output only. Not Linux. |
| Bonus | B01 (scripts) | Passed (macOS) in the audit's cases, checked at `41978c9` and `9206790`. |
| Bonus | B02 (argument completion) | Passed (macOS) for representative cases, checked at `41978c9` and `941d80d`. `kill -TE<Tab>` does not complete. |
| Bonus | B03 (full POSIX compliance) | Not confirmed. Needs a separate conformance check, which the audit did not run. Open: #17. |

Not yet confirmed: Linux interactive behaviour, the Linux leak check, B03, and the other terminal types (the audit tested `TERM` as xterm and dumb only). No row is marked complete.

## Issues

- Open: #9 (mandatory acceptance; audit rerun done, results recorded above, not closed), #17 (POSIX conformance and final quality audit), #74 (an interactive pipeline group stops after a failed `.`), #86 (the first Ctrl-C often fails to stop a fast loop; partly fixed by #87, still open), #88 (a stopped job inside a loop aborts the whole line).
- Closed on GitHub: #76, #77, #78, #80, #82, #83, #84, #40, #41, #66, #70.

## Open pull requests

None.

## Recent merges

- #87: a loop stops when any pipeline stage is interrupted (partly addresses #86).
- #85: `<`, `>`, `-nt`, `-ot` and `-ef` in `test`; WINCH accepted by `kill` and `trap`; early signals delivered to a job that has just started.
- #81: POSIX process IDs for `jobs`, `fg`, `bg` and `wait` (#80); finished jobs kept after `jobs -p`; `$!` set when `bg` resumes a job.
- #79: background jobs read the terminal and keep changed terminal settings (#76, #77); the terminal is restored when a signal ends the shell at the prompt (#78).
- #75: readable-code refactor. Comments removed from the sources and headers, and long functions split with clearer names.
- #73: EXIT trap runs at a fatal signal and descriptors are freed in children; the parts of an interactive pipeline run as subshells; `trap -p` shows signals in their default state; the shell ends when its terminal is gone while a key is awaited.
- #71: `type` and `command` report a failed write as a write error (#70).
- #69: `$'...'`, `case ;&`, `pipefail` and small POSIX differences.
- #68: character classes, startup options, prompts and ENV.
- #67: longer time limit for the job tests under a gcc sanitizer.
- #65: `set` options, `>|` and `<>`.
- #64: silent start when HISTFILE is a character device.
- #63: `trap` and `kill`.
- #62: `:`, PWD at startup, `test -n/-h/-t`, `pwd`, `true`, `false`, `umask`, `times`, `ulimit`.
- #61: `eval`, `.`, `exec`, `command` and `readonly`.
- #60: `test -n`, `-h` and `-t`.
- #59: `read` and `getopts`.
- #57: `:`, PWD initialization, and newline at the end of fg and bg output.
- #56: skip non-regular files and escape a typed `!` in completion.
- #49, #44, #42, #37, #35, #36, #33 and earlier: see the requirement rows above.

## Tests

- Standard checks are `make test`, `make sanitize`, `make test-fds` and `make test-pty`, plus `git diff --check`. The CI jobs are ubuntu, macos and sanitizers.
- Tests that use the PTY set `HISTFILE` to a test value, never the user's history file.
- macOS `/bin/bash` (3.2) and newer Bash differ on some statuses and on the `umask` copy operator. The tests accept either where POSIX leaves the status open.
- With gcc-16 and the sanitizer flags on macOS, the job tests need more than the earlier 10-second limit; #67 raised it.

## Next

1. Fix #86 (the remaining first-`^C` loss in fast loops) and #88 after independent QA and CI on the exact head SHA.
2. Check Linux interactive behaviour and Linux leaks, which the audit did not confirm.
3. POSIX conformance and quality audit (#17), including B03 and triage of #74.
4. Decide, once #86 and #88 are fixed, whether #9 can be closed and rows marked complete on the integrated revision.
