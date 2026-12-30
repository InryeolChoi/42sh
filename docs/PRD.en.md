[한국어](PRD.md)

# PRD

Build a stable POSIX-oriented shell in C from scratch. The deliverable is an executable named `42sh` with predictable command execution, diagnostics, job control, editing and no resource leaks. The project targets all Mandatory, all 13 Modular features and all 3 Bonus categories from subject v5.0. Evaluation requires complete Mandatory behavior before scoring later stages, and at least six Modular features for validation.

Use the local subject's printed pages 9–16 as the requirement source. Treat POSIX as the behavior baseline and Bash as a differential tool on the common subset. Keep Bash extensions and intentional project syntax (including ${?}) separate. Avoid copying other shell implementations. Use standard libc and permitted terminal libraries. A build without libft is intentional because this implementation does not use that library.

The user can run commands interactively and from a stream, recover cleanly from invalid input, operate stopped/background jobs and return to the terminal with its original state. Completion means an independently reproducible check for each matrix row. Bonus POSIX compliance remains a separate conformance project even after the named features work.

Delivery order is build and contracts, syntax and variables, integrated execution, process and terminal semantics, then optional features and systematic conformance. Advance independent tickets in parallel but keep main green.
