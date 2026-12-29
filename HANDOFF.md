# Handoff

Current as of `main` at `cfa2d7c` (PR #48 merged). Start from the GitHub state, not from this file alone: check `gh pr list` and `gh issue list` first, then read [PROGRESS.md](PROGRESS.md) and [the traceability matrix](docs/REQUIREMENTS.md).

## Open work

| Item | State | Next step |
| --- | --- | --- |
| PR #44 (#15), control structures, functions and positional parameters | Open, awaiting independent QA on the exact head SHA and CI | Run QA on the exact head SHA. If `main` changes first, merge `main` in and verify again. |
| PR #49 (#16), argument completion by context | Open, awaiting independent QA on the exact head SHA and CI | Run QA on the exact head SHA. Verify it again after #44 merges if they share files. |
| #17, POSIX conformance and final quality audit | Open | Run after the integrated features. |
| #9, mandatory acceptance and resource checks | Open. The final acceptance audit has not run. | Run the audit on the integrated `main`. Do not mark any mandatory row complete before then. |
| #38, #39, PWD initialization and the `:` builtin | Fix on branch `fix/colon-pwd`, merged with `main`, not yet a pull request | Open a pull request and run independent QA. |
| #46, fg and bg newline | Fix on branch `fix/fg-bg-newline`, merged with `main`, not yet a pull request | Open a pull request and run independent QA. |
| #40, #41, #43 | Open issues, not scheduled | Triage. |

## Rules

- Merge only after independent QA passes on the exact head SHA and the CI jobs (ubuntu, macos, sanitizers) pass.
- Before a commit, run `make test`, `make sanitize`, `make test-fds`, `make test-pty` and `git diff --check`.
- PTY tests set `HISTFILE=""`.
- Keep a QA checkout detached at the SHA under test, and do not edit it.
- Preserve incomplete branches and record their SHA in this file rather than discarding them.
