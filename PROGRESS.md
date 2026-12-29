# Progress

This ledger tracks coverage by requirement row, as of `main` at `2ee64ab` (PR #35 and PR #36 merged). A merged PR or a closed Issue does not by itself complete a subject category: the final acceptance audit in Issue #9 still has to run on the integrated revision.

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
| Modular | D08 | Merged (PR #35: history, history expansion, `fc`); final audit pending (#9) |
| Modular | D09, D10 | Open PR #42 (contextual completion and editing-mode switch); QA pending (#13) |
| Modular | D11, D12 | Open PR #37 (aliases and hash table); QA pending (#14) |
| Modular | D13 | Merged (PR #24, test builtin); final audit pending (#9) |
| Bonus | B01 | In progress (#15) |
| Bonus | B02 | Open (#16) |
| Bonus | B03 | Open (#17) |

## Issues

- Closed: #1, #2, #4, #5, #6, #7, #8, #10, #11, #12, #29, #34 (fixed in PR #36).
- Open: #9 (mandatory acceptance and resource checks, final audit still to run), #13 (contextual completion and edit modes; PR #42), #14 (aliases, hash and test; PR #37), #15 (script control structures and functions, in progress), #16 (argument completion), #17 (POSIX conformance and final quality audit), #38 and #39 (PWD initialization and the `:` builtin; fix on a branch, not yet a pull request), #40 (redirected background subshell delays command substitution), #41 (reverse search spins when the terminal hangs up with SIGHUP ignored), #43 (`HISTFILE=/dev/null` prints an error at every startup).

## Open pull requests

| PR | Head | Subject | State |
| --- | --- | --- | --- |
| #37 | `8ed86ee` | Aliases and the hash table of command paths | Awaiting independent QA on this head and CI |
| #42 | `566d26d` | Complete by context and switch the editing mode | Awaiting independent QA on this head and CI |

## Recent merges

- #36: keep the input line after an interrupt.
- #35: command history, history expansion and `fc`.
- #33: process substitution and nested here-document parsing.
- #32: mandatory acceptance defects, including wait behavior with inherited signal masks.
- #31: tab-stripping here-documents (`<<-`).
- #30: arithmetic expansion `$((...))`.
- #28, #26, #27: expansion context, quote-aware word expansion, reaping finished background jobs while the prompt waits.
- #24: `test` builtin.
- #25: command groups, subshells and command substitution.

## Tests

- Standard checks are `make test`, `make sanitize`, `make test-fds` and `make test-pty`. The CI jobs are ubuntu, macos and sanitizers.
- Tests that use the PTY set `HISTFILE=""` so that they never write to a user's history file.
- The final acceptance audit (#9) has not run on `main`. Until it does, no mandatory or modular row is marked complete beyond what the table above states.

## Next

1. Independent QA and CI for #37 and #42, then merge them in order and verify the second one again after the first merges.
2. Finish the script control structures (#15), then argument completion (#16).
3. Land the `:` builtin and PWD initialization fix (#38, #39) through a pull request with independent QA.
4. Final acceptance audit (#9) and POSIX conformance and quality audit (#17) on the integrated revision.
