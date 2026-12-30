[한국어](PROGRESS.md)

# Progress

This ledger tracks coverage by requirement row, as of `main` at `a8ce660`. A merged PR or a closed Issue does not by itself complete a subject category. The full acceptance audit in Issue #9 was run on macOS on the #87 heads: M08, M09, leak and crash checks at `941d80d` (same files as `7a3d22a`); M01–M07 at `9206790`. It was not rerun after #92. On the #92 head `3070863`, `make test`, `make test-fds`, `make test-pty` and `make sanitize` passed on macOS arm64 and Linux aarch64, and a valgrind leak check passed on Linux. On the #96 commits the same four test targets passed on macOS arm64 and Linux aarch64 (valgrind was not rerun). #9 was closed after the user checked the interactive behaviour. The POSIX audit in #17 is open.

Status key:
- **Passed (macOS)**: the checks listed in the audit passed on macOS. The audit did not run on Linux, so this is not a complete pass.
- **Known limit**: a limit found by the audit, recorded with the Issue that tracks it.
- **Not confirmed**: not checked, or not checked to the requirement.

| Part | Row | Audit result (#9, macOS) |
| --- | --- | --- |
| Mandatory | M01 (executable, Makefile, no crashes or leaks) | Passed (macOS). The audit checked leaks on macOS only; valgrind passed on Linux at `3070863`. |
| Mandatory | M02 (prompt, PATH, full line editing) | Passed (macOS). Known limit: after `^Z`, `stty` changes, `fg`, then a normal exit, the shell restores the settings from the stop. Bash does not do this. |
| Mandatory | M03 (redirections) | Passed (macOS). `>&file` is not supported; POSIX does not specify it. |
| Mandatory | M04 (pipes, lists, precedence) | Passed (macOS). |
| Mandatory | M05 (cd, echo, exit, type) | Passed (macOS). Differences are in output format or implementation-defined behaviour. |
| Mandatory | M06 (variables, environment) | Passed (macOS). |
| Mandatory | M07 (`${}`, `${?}`) | Passed (macOS). |
| Mandatory | M08 (jobs, fg, bg, `&`) | Passed (macOS). The notification output format differs from Bash. |
| Mandatory | M09 (signals) | Passed (macOS), except the first Ctrl-C in a fast loop (#86, closed as not planned: Bash does the same). |
| Mandatory | M09 (built-in options, POSIX) | Passed for the cases tested: options and output in 101 cases compared with `bash --posix`. Not every option combination was checked. |
| Modular | D01–D13 | Passed (macOS) in the audit's cases. The cases were run at `41978c9`; D01–D07, D11–D13 and B01 were rechecked at `9206790`, and D08–D10 and B02 at `941d80d` (same output as `41978c9` except for process IDs). D10 covers the listed keys; some vi key combinations were checked for output only. The audit did not run on Linux. |
| Bonus | B01 (scripts) | Passed (macOS) in the audit's cases, checked at `41978c9` and `9206790`. |
| Bonus | B02 (argument completion) | Passed (macOS) for representative cases, checked at `41978c9` and `941d80d`. `kill -TE<Tab>` does not complete. |
| Bonus | B03 (full POSIX compliance) | Not confirmed. [docs/POSIX.md](docs/POSIX.en.md) records the cases run against Issue 8, the known differences and what was not verified. Open: #17. |

Not yet confirmed: B03, a rerun of the audit on the current revision, and terminal types other than xterm and dumb. No row is marked complete.

## Issues

- Open: #17 (POSIX conformance and final quality audit).
- Closed as fixed: #9, #74, #88, #91, and earlier #40, #41, #66, #70, #76, #77, #78, #80, #82, #83, #84.
- Closed as not planned: #86 (the first Ctrl-C often fails to stop a fast loop).

## Open pull requests

None.

## Recent merges

- #96: fixed two job control races (a pipeline stage taking a signal before all stages had joined the group, and `wait` returning at once after `kill` of a stopped job) and named the directory in `cd` errors. These caused the occasional failure of `tests/terminal_pty.py`.
- #95: `PROGRESS.md` and `docs/` in Korean and English.
- #94: the known limits section was removed from the READMEs.
- #93: the POSIX conformance inventory, docs/POSIX.md.
- #92: a failed special built-in keeps the right shell; a stopped job ends only its loop; the pipeline stage list is freed (#74, #88, #91).
- #90: READMEs in Korean and English.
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

1. Decide which of the differences in docs/POSIX.md to fix, and check the rows it lists as not verified (#17).
2. Rerun the acceptance audit on the integrated revision before marking any row complete.
