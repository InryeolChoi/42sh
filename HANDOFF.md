# Handoff

Current as of `main` at `7a3d22a`. Start from the GitHub state, not from this file alone: check `gh pr list` and `gh issue list` first, then read [PROGRESS.md](PROGRESS.md) and [the traceability matrix](docs/REQUIREMENTS.md).

## Open work

| Item | State | Next step |
| --- | --- | --- |
| #86, the first Ctrl-C often fails to stop a fast loop | Open. #87 merged and partly resolves it; the remaining first-`^C` loss in fast loops is a known limit. No PR is open yet. | Once a PR exists, verify independent QA and CI on the exact head SHA before merging. |
| #88, a stopped job inside a loop aborts the whole line | Open. No PR is open yet. | Triage and fix on a new branch, then verify independent QA and CI on the exact head SHA before merging. |
| #9, mandatory acceptance and resource checks | Open. The audit was rerun on the #87 heads: M08, M09, leak and crash checks at `941d80d` (same files as `7a3d22a`), M01–M07 at `9206790` (macOS, PTY, compared with `bash` 5.3 `--posix`); M01–M08 passed, and M09 passed except the first-`^C` limit in #86. Not confirmed: B03, Linux interactive behaviour and the Linux leak check. Issue stays open. | Confirm the Linux checks and B03, then decide whether to close #9 and mark rows complete after #86 and #88 are fixed. Do not mark any row complete before then. |
| #17, POSIX conformance and final quality audit | Open | Run B03 conformance and triage #74. |
| #74, an interactive pipeline group stops after a failed `.` | Open | Triage with #17. |

No pull requests are open.

## Rules

- Merge only after independent QA passes on the exact head SHA and the CI jobs (ubuntu, macos, sanitizers) pass.
- Before a commit, run `make test`, `make sanitize`, `make test-fds`, `make test-pty` and `git diff --check`.
- PTY tests set `HISTFILE` to a test value.
- Keep a QA checkout detached at the SHA under test, and do not edit it.
- Preserve incomplete branches and record their SHA in this file rather than discarding them.
