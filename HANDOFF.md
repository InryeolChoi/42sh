# Handoff

Current as of `main` at `6699244`. Start from the GitHub state, not from this file alone: check `gh pr list` and `gh issue list` first, then read [PROGRESS.md](PROGRESS.md) and [the traceability matrix](docs/REQUIREMENTS.md).

## Open work

| Item | State | Next step |
| --- | --- | --- |
| PR #71, type and command report a failed write (#70) | Open, awaiting independent QA on the exact head SHA and CI | Run QA on the exact head SHA. If `main` changes first, merge `main` in and verify again. |
| #9, mandatory acceptance and resource checks | Open. The final acceptance audit has not run. | Run the audit on the integrated `main`. Do not mark any mandatory row complete before then. |
| #17, POSIX conformance and final quality audit | Open | Run after the integrated features, including #66. |
| #66, EXIT trap does not run on an untrapped INT or TERM | Open | Triage with #17. |
| #40, #41 | Open | Triage. |

## Rules

- Merge only after independent QA passes on the exact head SHA and the CI jobs (ubuntu, macos, sanitizers) pass.
- Before a commit, run `make test`, `make sanitize`, `make test-fds`, `make test-pty` and `git diff --check`.
- PTY tests set `HISTFILE` to a test value.
- Keep a QA checkout detached at the SHA under test, and do not edit it.
- Preserve incomplete branches and record their SHA in this file rather than discarding them.
