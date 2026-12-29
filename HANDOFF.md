# Handoff

Current as of `main` at `41978c9`. Start from the GitHub state, not from this file alone: check `gh pr list` and `gh issue list` first, then read [PROGRESS.md](PROGRESS.md) and [the traceability matrix](docs/REQUIREMENTS.md).

## Open work

| Item | State | Next step |
| --- | --- | --- |
| PR #79, background stdin, stty and fatal-signal terminal restore (#76, #77, #78) | Open. Independent QA passed; macOS CI pending. | Confirm macOS CI on the exact head SHA, then merge. If `main` changes first, merge `main` in and verify again. |
| PR #81, POSIX process IDs for jobs, fg, bg and wait (#80) | Open. Independent QA passed; macOS CI pending. | Confirm macOS CI on the exact head SHA, then merge. If `main` changes first, merge `main` in and verify again. |
| #9, mandatory acceptance and resource checks | Open. The audit found defects in M01, M02 and M08 (three fixes pending in #79 and #81). B03 is not yet confirmed. Linux interactive behaviour and the Linux leak check are not yet confirmed. | After #79 and #81 merge, rerun the audit on the integrated `main`. Do not mark any mandatory row complete before then. |
| #17, POSIX conformance and final quality audit | Open | Run after the integrated features, including triage of #74. |
| #74, an interactive pipeline group stops after a failed `.` | Open | Triage with #17. |

## Rules

- Merge only after independent QA passes on the exact head SHA and the CI jobs (ubuntu, macos, sanitizers) pass.
- Before a commit, run `make test`, `make sanitize`, `make test-fds`, `make test-pty` and `git diff --check`.
- PTY tests set `HISTFILE` to a test value.
- Keep a QA checkout detached at the SHA under test, and do not edit it.
- Preserve incomplete branches and record their SHA in this file rather than discarding them.
