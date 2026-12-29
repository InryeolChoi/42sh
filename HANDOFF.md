# Handoff

Restore from the actual GitHub state and detached QA SHA. Read [PROGRESS.md](PROGRESS.md) and [the matrix](docs/REQUIREMENTS.md), then inspect worktree state before resuming. Use the Herdr pane inventory to resolve the current role and worktree; names and checkout state are the stable anchors.

| Issue | Work |
| --- | --- |
| #6 | Pipeline, redirection ordering, reversible FD state and heredoc collection are prepared. Confirm full QA/CI evidence before merge. Nested fd-save scopes with grouping need additional review in #11. |
| #7 | Initial builtins checkpoint exists. Complete option semantics and retest parent state, redirections and command-local assignments. |
| #12 | Arithmetic expansion $((...)) is prepared on feat/arithmetic: the evaluator lives in src/arithmetic.c, the expansion in src/expand.c, with a unit test and a Bash comparison. The assignment operators, the bitwise operators and the logical negation are in, every recursive path of the evaluator is bounded, the part between a "?" and a ":" is a whole expression as in C, and a $(() whose parentheses do not pair up is a command substitution. Bash's wrap-around on overflow, its arrays and process substitution stay open. |
| #29 | The `feat/heredoc-strip` worktree contains the `<<-` implementation and parser, Bash-differential, and interactive PTY tests. Resume from that worktree; the completed SHA and verification statuses are in the ops-records handoff. |
| #8 | Implement process groups, foreground terminal handoff, stopped/background wait state and interactive editing against a PTY. Begin once #6 and #7 are integrated. |
| #9–#17 | Use the native blocking graph. Track every row with [REQUIREMENTS.md](docs/REQUIREMENTS.md). |

Keep independent QA in a detached checkout. Preserve incomplete branches and record their SHA instead of losing work in a pane restart. Use the private Herdr backup's handoff procedure only after verified exhaustion and a clean checkpoint.
