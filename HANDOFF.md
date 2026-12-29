# Handoff

Current as of `main` at `fe297f2`. Start from the GitHub state, not from this file alone: check `gh pr list` and `gh issue list` first, then read [PROGRESS.md](PROGRESS.md) and [the traceability matrix](docs/REQUIREMENTS.md).

## Open work

| Item | State | Next step |
| --- | --- | --- |
| PR #35 (`434d779`), history, history expansion, `fc` (#13 part) | Open, awaiting independent QA on this head and CI | Run QA on the exact head SHA. If `main` changes first, merge `main` in and verify again. |
| PR #36 (`78a1753`), keep input after an interrupt (#34) | Open, awaiting independent QA on this head and CI | Run QA on the exact head SHA. It changes `tests/editor_pty.py`, as does #35, so verify the second one again after the first merges. |
| #14, aliases, hash and test | In progress. The test builtin is merged (PR #24). Alias/unalias (D11) and hash (D12) are not on `main`. | Continue on the alias/hash work. |
| #13, completion and edit modes | Open. History is in PR #35. Contextual completion and `set -o vi`/`emacs` are not merged. | Continue after #35 merges. |
| #15, script control structures and functions | Open | Not started on `main`. |
| #16, argument completion | Open | Not started on `main`. |
| #17, POSIX conformance and final quality audit | Open | Run after the integrated features. |
| #9, mandatory acceptance and resource checks | Open. The final acceptance audit has not been completed. | Run the audit on the integrated `main`. Do not mark any mandatory row complete before then. |

## Rules

- Merge only after independent QA passes on the exact head SHA and the CI jobs (ubuntu, macos, sanitizers) pass.
- Before a commit, run `make test`, `make sanitize`, `make test-fds`, `make test-pty` and `git diff --check`.
- PTY tests set `HISTFILE=""`.
- Keep a QA checkout detached at the SHA under test, and do not edit it.
- Preserve incomplete branches and record their SHA in this file rather than discarding them.
