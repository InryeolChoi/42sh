[한국어](ARCHITECTURE.md)

# Architecture

Input driver → lexer → parser → AST → expansion → executor → process/redirection layer. The shell state supplies variables, last status, terminal state and job registry. Build and release use ordinary make and GitHub Actions.

| Boundary | Contract |
| --- | --- |
| Input | Assemble a complete command and continue on incomplete syntax. Heredoc bodies attach to redirection nodes in source order before execution. |
| Lexer | Return owned tokens with zero-based byte offsets and raw word text. Preserve quote and escape characters until expansion. Emit SH_END. |
| Parser/AST | Build an owned tree with pipe tighter than AND/OR, then sequence/background. AND/OR associate left-to-right. Use ordered redirection lists. Only adjacent, decimal, unquoted tokens before redirection operators become explicit fd numbers. Empty input succeeds with a null root. |
| Expansion | Own produced fields, preserve quoting through field splitting/glob stages and distinguish assignment and redirection contexts. Control substitutions later recurse through a forked execution context. |
| Variables | State owns its entries. Lookup borrows storage; set/unset may invalidate entries. Exported environment arrays are independent, null-terminated and explicitly freed. Setting an existing exported variable preserves the export bit. |
| Executor | Parent performs stateful standalone builtins with reversible descriptors. Pipeline stages and subshells run in children. Track wait status and use the last stage for default pipeline status. |
| Jobs and signals | Job registry owns process-group membership and status. Keep signal handlers minimal, and restore terminal foreground ownership and modes after waits. |
| Editing | Adapter isolates terminal/editing state. Noninteractive paths do not print a prompt or modify terminal modes. |

On failure allocating or parsing, release partial objects, set the output to empty, and return a specific result. Free helpers accept empty objects. Run integration, differential, PTY, sanitizer and FD checks at their respective boundaries.

The [wiki](https://github.com/InryeolChoi/42sh/wiki/Architecture-EN) explains the code file by file and function by function.
