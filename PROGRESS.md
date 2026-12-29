# Progress

This ledger tracks coverage by requirement row, as of `main` at `c31eecf`. A merged PR or a closed Issue does not by itself complete a subject category: the final acceptance audit in Issue #9 has not finished on the integrated revision, and the POSIX conformance audit in #17 is open.

Status key:
- **Merged**: the work is on `main`.
- **Open**: not finished.

| Part | Row | Status |
| --- | --- | --- |
| Mandatory | M01 (executable, Makefile, no crashes or leaks) | Merged; defect found by #9 fixed in #79 (#76, #77, #78); #9 to be rerun |
| Mandatory | M02 (prompt, PATH, full line editing) | Merged; defect found by #9 fixed in #79 (#78); #9 to be rerun |
| Mandatory | M03–M07, M09 | Merged; final audit pending (#9) |
| Mandatory | M08 (jobs, fg, bg, &) | Merged; defects found by #9 fixed in #81 (#80) and #79 (#76); #9 to be rerun |
| Modular | D01–D13 | Merged; final audit pending (#9) |
| Bonus | B01 (scripts) | Merged (#44); final audit pending (#9) |
| Bonus | B02 (argument completion) | Merged (#49); final audit pending (#9) |
| Bonus | B03 (full POSIX compliance) | Partly checked, not yet confirmed by #9. Round 5 merged in #85. Open: #17. Remaining gaps: #74, and a Ctrl-C loop issue (#86, fix in progress) |

Not yet confirmed by #9: Linux interactive behaviour and the Linux leak check. No row is marked complete.

## Issues

- Open: #9 (mandatory acceptance and resource checks; final audit not finished), #17 (POSIX conformance and final quality audit), #74 (an interactive pipeline group stops after a failed `.`), #86 (the first Ctrl-C often fails to stop a fast loop; fix in progress).
- Closed on GitHub since the previous update: #76, #77, #78, #80, #82, #83, #84. Earlier: #40, #41, #66, #70.

## Open pull requests

None.

## Recent merges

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

1. Merge the fix for #86 after independent QA and CI on the exact head.
2. Rerun the final acceptance audit (#9) on the integrated `main`, including the Linux interactive and Linux leak checks that are not yet confirmed. Only then mark rows complete.
3. POSIX conformance and quality audit (#17), including triage of #74.
