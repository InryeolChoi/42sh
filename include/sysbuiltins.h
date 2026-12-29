#ifndef SYSBUILTINS_H
#define SYSBUILTINS_H

int sh_umask_builtin(char *const argv[]);
int sh_ulimit_builtin(char *const argv[]);
int sh_times_builtin(char *const argv[]);

#endif
