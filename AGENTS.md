# 42sh developer instructions

- Implement from scratch in C. Keep the local subject and extracted text out of Git. Use docs/PRD.md and docs/REQUIREMENTS.md for traceability.
- Lead assigns one writer per Issue worktree. Use feature branches and PRs. Support the QA checkout without editing it. Merge only after independent QA on the PR head and successful CI.
- Keep interface ownership boundaries described in docs/ARCHITECTURE.md. Discuss cross-module interface changes with Lead before editing shared headers.
- Run make test and make sanitize. Use Bash comparisons only where the project behavior matches Bash. Add PTY and descriptor checks when the corresponding behavior exists.
- Record checkpoints in PROGRESS.md and recovery information in HANDOFF.md. Keep credentials, logs and private machine paths outside the repository.
