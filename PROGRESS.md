# Progress

This ledger tracks coverage by requirement row, as of `main` at `41978c9`. A merged PR or a closed Issue does not by itself complete a subject category: the final acceptance audit in Issue #9 is in progress on the integrated revision and has not finished, and the POSIX conformance audit in #17 is open.

Status key:
- **Merged**: the work is on `main`.
- **Open PR**: the work exists as a pull request whose independent QA or CI is not finished.
- **Open**: not finished.

| Part | Row | Status |
| --- | --- | --- |
| Mandatory | M01 (executable, Makefile, no crashes or leaks) | Merged; #9 audit found a defect, fix pending in #79 (#76, #77, #78) |
| Mandatory | M02 (prompt, PATH, full line editing) | Merged; #9 audit found a defect, fix pending in #79 (#78) |
| Mandatory | M03–M07, M09 | Merged; final audit in progress (#9) |
| Mandatory | M08 (jobs, fg, bg, &) | Merged; #9 audit found a defect, fix pending in #81 (#80) and #79 (#76) |
| Modular | D01–D13 | Merged; final audit in progress (#9) |
| Bonus | B01 (scripts) | Merged (#44); final audit in progress (#9) |
| Bonus | B02 (argument completion) | Merged (#49); final audit in progress (#9) |
| Bonus | B03 (full POSIX compliance) | Partly checked; not yet confirmed by #9; open (#17). Remaining gap: #74 |

Not yet confirmed by #9: Linux interactive behaviour and the Linux leak check. No row is marked complete.

## Issues

- Open: #9 (mandatory acceptance and resource checks; final audit in progress, not finished), #17 (POSIX conformance and final quality audit), #74 (an interactive pipeline group stops after a failed `.`), #76 (background jobs read `/dev/null` even with job control), #77 (terminal settings changed by a command are reverted), #78 (terminal stays raw when a signal kills the shell during line editing), #80 (jobs, fg and bg differ from POSIX in the list of known process IDs).
- Closed on GitHub since the previous update: #40, #41, #66, #70.

## Open pull requests

| PR | Subject | State |
| --- | --- | --- |
| #79 | Keep background stdin, keep stty changes and restore the terminal on fatal signals (#76, #77, #78) | Independent QA passed; macOS CI pending |
| #81 | Follow POSIX for the process IDs known to jobs, fg, bg and wait (#80) | Independent QA passed; macOS CI pending |

## Recent merges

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

1. Wait for macOS CI on #79 and #81, then merge them after the exact-head QA result is recorded.
2. Finish the final acceptance audit (#9) on the integrated `main`, including the Linux interactive and Linux leak checks that are not yet confirmed, and only then mark rows complete.
3. POSIX conformance and quality audit (#17), including triage of #74.
