# Progress

This ledger tracks coverage by requirement row, as of `main` at `cfa2d7c` (PR #48 merged). A merged PR or a closed Issue does not by itself complete a subject category: the final acceptance audit in Issue #9 still has to run on the integrated revision.

Status key:
- **Merged**: the work is on `main`.
- **Open PR**: the work exists as a pull request whose independent QA or CI is not finished.
- **Open**: no merged work yet.

| Part | Row | Status |
| --- | --- | --- |
| Mandatory | M01–M06, M08–M09 | Merged across earlier PRs; final audit pending (#9) |
| Mandatory | M07 | Verified on `main` after PR #20; final audit pending (#9) |
| Modular | D01–D02, D03 | Merged (#10, #26); final audit pending (#9) |
| Modular | D04–D05 | Merged (#11); final audit pending (#9) |
| Modular | D06–D07 | Merged (#12 closed via #30 and #33); final audit pending (#9) |
| Modular | D08 | Merged (PR #35: history, history expansion, `fc`); final audit pending (#9) |
| Modular | D09, D10 | Merged (PR #42: contextual completion, editing-mode switch); final audit pending (#9) |
| Modular | D11, D12 | Merged (PR #37: aliases, hash table); final audit pending (#9) |
| Modular | D13 | Merged (PR #24, test builtin); final audit pending (#9) |
| Bonus | B01 | Open PR #44 (control structures, functions, positional parameters; #15), awaiting independent QA |
| Bonus | B02 | Open PR #49 (argument completion; #16), awaiting independent QA |
| Bonus | B03 | Open (#17) |

## Issues

- Closed: #1, #2, #4, #5, #6, #7, #8, #10, #11, #12, #13, #14, #29, #34.
- Open: #9 (mandatory acceptance and resource checks; final audit still to run), #15 (PR #44), #16 (PR #49), #17 (POSIX conformance and final quality audit).
- Open, with a fix on a branch but no pull request yet: #38 and #39 (PWD initialization and the `:` builtin; `fix/colon-pwd`), #46 (fg and bg end the job line with a newline; `fix/fg-bg-newline`).
- Open, not yet scheduled: #40 (redirected background subshell delays command substitution), #41 (reverse search spins when the terminal hangs up with SIGHUP ignored), #43 (`HISTFILE=/dev/null` prints an error at every startup).

## Open pull requests

| PR | Subject | State |
| --- | --- | --- |
| #44 | Control structures, functions and positional parameters (#15) | Awaiting independent QA on the exact head and CI |
| #49 | Command and builtin argument completion by context (#16) | Awaiting independent QA on the exact head and CI |

## Recent merges

- #48: bracketed paste, line by line.
- #42: contextual completion and editing-mode switch.
- #37: aliases and the hash table of command paths.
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
- With gcc-16 and the sanitizer flags, `tests/jobs.c` "fast exits" fails on `main` (and on earlier commits). The default compiler passes it. This is recorded and not yet tracked as an Issue.
- The final acceptance audit (#9) has not run on `main`. Until it does, no mandatory or modular row is marked complete beyond what the table above states.

## Next

1. Independent QA and CI for #44 and #49, then merge them in order and verify the second one again after the first merges.
2. Land the `:` builtin and PWD initialization fix (#38, #39) and the fg/bg newline fix (#46) through pull requests with independent QA.
3. Final acceptance audit (#9) and POSIX conformance and quality audit (#17) on the integrated revision.
4. Triage #40, #41 and #43.
