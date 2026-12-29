# Progress

This ledger tracks coverage by requirement row, as of `main` at `6699244`. A merged PR or a closed Issue does not by itself complete a subject category: the final acceptance audit in Issue #9 still has to run on the integrated revision, and the POSIX conformance audit in #17 is open.

Status key:
- **Merged**: the work is on `main`.
- **Open PR**: the work exists as a pull request whose independent QA or CI is not finished.
- **Open**: not finished.

| Part | Row | Status |
| --- | --- | --- |
| Mandatory | M01–M09 | Merged; final audit pending (#9) |
| Modular | D01–D13 | Merged; final audit pending (#9) |
| Bonus | B01 (scripts) | Merged (#44); final audit pending (#9) |
| Bonus | B02 (argument completion) | Merged (#49); final audit pending (#9) |
| Bonus | B03 (full POSIX compliance) | Partly checked; open (#17). Known gaps: #66, #70 (PR #71 open) |

## Issues

- Open: #9 (mandatory acceptance and resource checks; final audit still to run), #17 (POSIX conformance and final quality audit), #40 (redirected background subshell delays command substitution), #41 (reverse search spins when the terminal hangs up with SIGHUP ignored), #66 (EXIT trap does not run when the shell ends on an untrapped INT or TERM), #70 (type reports "not found" when writing its output fails; fix in PR #71).
- Closed since the last update: #13, #14, #15, #16, #38, #39, #43, #46, #58 (test time limit for the gcc-16 sanitizer build, #67), #34, #45, #47, #50–#55.

## Open pull requests

| PR | Subject | State |
| --- | --- | --- |
| #71 | Report a failed write from type and command as a write error (#70) | Awaiting independent QA on the exact head and CI |

## Recent merges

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

- Standard checks are `make test`, `make sanitize`, `make test-fds` and `make test-pty`. The CI jobs are ubuntu, macos and sanitizers.
- Tests that use the PTY set `HISTFILE` to a test value, never the user's history file.
- macOS `/bin/bash` (3.2) and newer Bash differ on some statuses and on the `umask` copy operator. The tests accept either where POSIX leaves the status open.
- With gcc-16 and the sanitizer flags on macOS, the job tests need more than the earlier 10-second limit; #67 raised it.

## Next

1. Independent QA and CI for #71, then merge it.
2. Final acceptance audit (#9) on the integrated `main`.
3. POSIX conformance and quality audit (#17), including #66.
4. Triage #40 and #41.
