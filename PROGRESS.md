# Progress

This ledger tracks coverage by requirement row, as of `main` at `41978c9`. A merged PR or a closed Issue does not by itself complete a subject category: the final acceptance audit in Issue #9 is in progress on the integrated revision and has not finished, and the POSIX conformance audit in #17 is open.

Status key:
- **Merged**: the work is on `main`.
- **Open**: not finished.

| Part | Row | Status |
| --- | --- | --- |
| Mandatory | M01–M09 | Merged; final audit in progress (#9) |
| Modular | D01–D13 | Merged; final audit in progress (#9) |
| Bonus | B01 (scripts) | Merged (#44); final audit in progress (#9) |
| Bonus | B02 (argument completion) | Merged (#49); final audit in progress (#9) |
| Bonus | B03 (full POSIX compliance) | Partly checked; open (#17). Remaining gap: #74 |

## Issues

- Open: #9 (mandatory acceptance and resource checks; final audit in progress, not finished), #17 (POSIX conformance and final quality audit), #74 (an interactive pipeline group stops after a failed `.`).
- Closed on GitHub since the previous update: #40, #41, #66, #70.

## Open pull requests

None.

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

1. Finish the final acceptance audit (#9) on the integrated `main`, and only then mark rows complete.
2. POSIX conformance and quality audit (#17), including triage of #74.
