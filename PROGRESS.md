# Progress

This ledger tracks coverage by requirement row, as of `main` at `fe297f2` (PR #33 merged). A merged PR or a closed Issue does not by itself complete a subject category: the final acceptance audit in Issue #9 still has to run on the integrated revision.

Status key:
- **Merged**: the work is on `main`.
- **Open PR**: the work exists as a pull request whose independent QA or CI is not finished.
- **In progress**: work is underway but not merged.
- **Open**: no merged work yet.

| Part | Row | Status |
| --- | --- | --- |
| Mandatory | M01–M06, M08–M09 | Merged across earlier PRs; final audit pending (#9) |
| Mandatory | M07 | Verified on `main` after PR #20; final audit pending (#9) |
| Modular | D01–D02, D03 | Merged (#10, #26); final audit pending (#9) |
| Modular | D04–D05 | Merged (#11); final audit pending (#9) |
| Modular | D06–D07 | Merged (#12 closed via #30 and #33); final audit pending (#9) |
| Modular | D08 | Open PR #35 (history, history expansion, fc); QA pending |
| Modular | D09, D10 | Open: contextual completion and vi/Readline modes (#13) |
| Modular | D11, D12 | In progress (#14). Alias/unalias and hash not yet on `main` |
| Modular | D13 | Merged (PR #24, test builtin); final audit pending (#9) |
| Bonus | B01–B03 | Open (#15, #16, #17) |

Interrupt handling: Issue #34 (input lost after a fast Ctrl-C) is fixed in open PR #36; QA pending.

## Issues

- Closed: #1, #2, #4, #5, #6, #7, #8, #10, #11, #12, #29.
- Open: #9 (mandatory acceptance and resource checks, final audit still to run), #13 (history, completion and edit modes), #14 (aliases, hash and test), #15 (script control structures and functions), #16 (argument completion), #17 (POSIX conformance and final quality audit), #34 (see above).

## Open pull requests

| PR | Head | Subject | State |
| --- | --- | --- | --- |
| #35 | `434d779` | History, history expansion and `fc` | Awaiting independent QA on this head and CI |
| #36 | `78a1753` | Keep the input line after an interrupt (#34) | Awaiting independent QA on this head and CI |

Both pull requests change `tests/editor_pty.py`. After one is merged, the other needs `main` merged in and must be verified again.

## Recent merges

- #33: process substitution and nested here-document parsing (`fe297f2`).
- #32: mandatory acceptance defects, including wait behavior with inherited signal masks.
- #31: tab-stripping here-documents (`<<-`).
- #30: arithmetic expansion `$((...))`.
- #28, #26, #27: expansion context, quote-aware word expansion, reaping finished background jobs while the prompt waits.
- #24: `test` builtin.
- #25: command groups, subshells and command substitution.

## Tests

- Standard checks are `make test`, `make sanitize`, `make test-fds` and `make test-pty`. The CI jobs are ubuntu, macos and sanitizers.
- Tests that use the PTY set `HISTFILE=""` so that they never write to a user's history file.
- The team has not yet run the final acceptance audit (#9) on `main`. Until it does, no mandatory or modular row is marked complete beyond what the table above states.

## Next

1. Independent QA and CI for #35 and #36, then merge them in order.
2. Alias, unalias and hash (#14), then the rest of #13 (completion and `set -o vi`/`emacs`).
3. Script control structures and functions (#15), argument completion (#16).
4. Final acceptance audit (#9) and POSIX conformance and quality audit (#17) on the integrated revision.
