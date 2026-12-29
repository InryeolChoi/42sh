# Handoff

Current as of `main` at `c31eecf`. Start from the GitHub state, not from this file alone: check `gh pr list` and `gh issue list` first, then read [PROGRESS.md](PROGRESS.md) and [the traceability matrix](docs/REQUIREMENTS.md).

## Open work

| Item | State | Next step |
| --- | --- | --- |
| #86, the first Ctrl-C often fails to stop a fast loop | Open. Fix in progress; no PR is open yet. | Once a PR exists, verify independent QA and CI on the exact head SHA before merging. |
| #9, mandatory acceptance and resource checks | Open. The defects found in M01, M02 and M08 are fixed on `main` (#79, #81). The audit must be rerun. B03 is not yet confirmed. Linux interactive behaviour and the Linux leak check are not yet confirmed. | Rerun the audit on the integrated `main`, including #86 when it merges. Do not mark any mandatory row complete before then. |
| #17, POSIX conformance and final quality audit | Open | Run after the integrated features, including triage of #74. |
| #74, an interactive pipeline group stops after a failed `.` | Open | Triage with #17. |

No pull requests are open.

## Rules

- Merge only after independent QA passes on the exact head SHA and the CI jobs (ubuntu, macos, sanitizers) pass.
- Before a commit, run `make test`, `make sanitize`, `make test-fds`, `make test-pty` and `git diff --check`.
- PTY tests set `HISTFILE` to a test value.
- Keep a QA checkout detached at the SHA under test, and do not edit it.
- Preserve incomplete branches and record their SHA in this file rather than discarding them.
