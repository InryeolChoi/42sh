# Handoff

Current as of `main` at `41978c9`. Start from the GitHub state, not from this file alone: check `gh pr list` and `gh issue list` first, then read [PROGRESS.md](PROGRESS.md) and [the traceability matrix](docs/REQUIREMENTS.md).

## Open work

| Item | State | Next step |
| --- | --- | --- |
| #9, mandatory acceptance and resource checks | Open. The final acceptance audit is in progress and has not finished. | Finish the audit on the integrated `main`. Do not mark any mandatory row complete before then. |
| #17, POSIX conformance and final quality audit | Open | Run after the integrated features, including triage of #74. |
| #74, an interactive pipeline group stops after a failed `.` | Open | Triage with #17. |

No pull requests are open.

## Rules

- Merge only after independent QA passes on the exact head SHA and the CI jobs (ubuntu, macos, sanitizers) pass.
- Before a commit, run `make test`, `make sanitize`, `make test-fds`, `make test-pty` and `git diff --check`.
- PTY tests set `HISTFILE` to a test value.
- Keep a QA checkout detached at the SHA under test, and do not edit it.
- Preserve incomplete branches and record their SHA in this file rather than discarding them.
