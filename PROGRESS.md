# Progress

This ledger tracks independently verified coverage by requirement row. Passing a component or draft branch does not complete a subject category.

| Part | Verified complete on main after PR #20 | In progress |
| --- | --- | --- |
| Mandatory | M07, basic braced expansion and last status | M01–M06, M08–M09 |
| Modular | 0 of 13 | D01 has lexer and basic expansion coverage. Other rows remain open. |
| Bonus | 0 of 3 | Script grammar, argument completion and full POSIX conformance remain open. |

## GitHub and tests

- Herdr backup is in its own private repository. Its simulated handoff suite passed 11 checks.
- The project has 16 requirement and delivery Issues. Native blocking links drive the next eligible work.
- PRs #3, #18, #19 and #20 cover foundation, variable state, parser and basic runtime. Linux and macOS regular CI and Linux ASan/UBSan passed on their verified revisions.
- Pipeline and redirection branch, Issue #6, has local strict, ASan/UBSan, 11 redirection cases, and 128 pipelines under an FD limit of 32. Its independent QA and remote CI are tracked with its PR.
- Builtins, Issue #7, has a branch checkpoint and initial end-to-end tests. POSIX option coverage remains open.
- Arithmetic expansion, Issue #12 first half, has a branch checkpoint on feat/arithmetic: src/arithmetic.c evaluates an expression with the subject operators, src/expand.c expands $((...)), and tests/arithmetic.sh compares with Bash. The assignment operators, the bitwise operators and the logical negation were added after the review, every recursive path of the evaluator is bounded, the part between a "?" and a ":" is a whole expression as in C, and a $(() whose parentheses do not pair up is a command substitution. Local strict, ASan/UBSan, FD and PTY runs pass on that branch. Bash's wrap-around on overflow and its arrays are not implemented.
- Issue #29 implements tab-stripping here-documents (`<<-`) with parser, Bash-differential, and interactive PTY coverage. Strict, sanitizer, descriptor, and PTY checks are recorded in the issue handoff.

## Rework and agents

- Claude Code implemented the lexer/parser and ordered redirection engine. It fixed hidden saved descriptors becoming visible to user dup operands, with a failing-before regression.
- QA Codex found a command-substitution comment boundary bug. It independently verified both reproductions after the fix, plus 15 nearby cases and 653,675 syntax assertions.
- QA Codex found three runtime bugs: stdin read-ahead, executable text without a shebang, and stack overflow on long command lists. Lead addressed these and QA verified 14 cases, including a 160,000-assignment input.
- Lead designed the interfaces, implemented variable storage and the executor, and is integrating pipelines, heredocs and builtins.
- OpenCode's skill catalog was verified locally. No paid OpenCode calls were submitted in this development run. The observed usage alert was a Codex warning, not exhaustion. No live automatic handoff occurred.

## Next

Finish independent redirection and builtin review. Then implement job control, signal handling and PTY-driven editing. Defer the final conformance and leak claims until the full feature set is integrated.
