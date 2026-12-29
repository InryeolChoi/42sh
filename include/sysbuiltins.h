#ifndef SYSBUILTINS_H
#define SYSBUILTINS_H

/* Builtins that set or report process state: the file mode creation mask,
   resource limits, and the CPU times of the shell and its children. */
int sh_umask_builtin(char *const argv[]);
int sh_ulimit_builtin(char *const argv[]);
int sh_times_builtin(char *const argv[]);

#endif
