# Handoff

Current as of `main` at `2ee64ab` (PR #35 and PR #36 merged). Start from the GitHub state, not from this file alone: check `gh pr list` and `gh issue list` first, then read [PROGRESS.md](PROGRESS.md) and [the traceability matrix](docs/REQUIREMENTS.md).

## Open work

| Item | State | Next step |
| --- | --- | --- |
| PR #37 (`8ed86ee`), aliases and hash table (#14, D11–D12) | Open, awaiting independent QA on this head and CI | Run QA on the exact head SHA. If `main` changes first, merge `main` in and verify again. |
| PR #42 (`566d26d`), contextual completion and editing-mode switch (#13, D09–D10) | Open, awaiting independent QA on this head and CI | Run QA on the exact head SHA. It and #37 may both touch shared files, so verify the second one again after the first merges. |
| #15, script control structures and functions | In progress | Continue on the branch and open a pull request when it is ready for QA. |
| #16, argument completion | Open | Not started on `main`. |
| #17, POSIX conformance and final quality audit | Open | Run after the integrated features. |
| #9, mandatory acceptance and resource checks | Open. The final acceptance audit has not run. | Run the audit on the integrated `main`. Do not mark any mandatory row complete before then. |
| #38, #39, PWD initialization and the `:` builtin | Fix on branch `fix/colon-pwd` at `959c87f`, not yet a pull request | Open a pull request and run independent QA. |
| #40, #41, #43 | Open issues | Triage after the items above. |

## Rules

- Merge only after independent QA passes on the exact head SHA and the CI jobs (ubuntu, macos, sanitizers) pass.
- Before a commit, run `make test`, `make sanitize`, `make test-fds`, `make test-pty` and `git diff --check`.
- PTY tests set `HISTFILE=""`.
- Keep a QA checkout detached at the SHA under test, and do not edit it.
- Preserve incomplete branches and record their SHA in this file rather than discarding them.
