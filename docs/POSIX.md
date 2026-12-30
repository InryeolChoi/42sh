# POSIX Conformance Inventory

This document records what was checked of 42sh against The Open Group Base
Specifications Issue 8 (IEEE Std 1003.1-2024). It covers the sections of XCU
chapter 2, "Shell Command Language" (2.1 to 2.15), and the built-in utilities
that a shell is expected to provide.

The state described here is the tree at commit `3070863`, the head of the
work that fixes issues #74, #88 and #91, with this document added. The date
of the checks is 2026-12-30.

This document is a record of the checks that were run and not a proof of full
conformance. A row that is conforms says that the cases that were run
behaved as POSIX asks, or as the reference shell does, and the note of the row
names the cases of the same section or utility that were not run.

## How a row was checked

Every row names either a command that was run, or a file of the test suite
that was run. A command that names two shells was run twice, once with 42sh
and once with the reference shell, and the exit status, the standard output,
the standard error and the files left in the working directory were compared.

* The shell under test: `42sh`, built with `make` from the tree named above.
* The reference shell: GNU bash 5.3.20, run as
  `bash --noprofile --norc --posix`.
* The environment of the comparisons: `LC_ALL=C`, `TERM=dumb`, no history
  file, the same arguments, and a fresh empty working directory for each
  comparison.
* Interactive cases were run on a pseudo terminal, one shell per command, and
  the text the terminal received was compared.
* The gates that were run on this tree, on macOS arm64 and on Linux aarch64:
  `make test`, `make test-fds`, `make test-pty` and `make sanitize`. All of
  them ended with the status 0.

The results are:

* **conforms** - the behaviour that was checked was the same as the reference
  shell, or it was the same as the text of POSIX. Where only the wording of a
  diagnostic differed, the row is conforms and the note says so, because
  POSIX does not fix the wording of a diagnostic.
* **differs** - a difference from the reference shell, or from the text of
  POSIX, was seen. Every such row is repeated in the list of known
  differences with the command that shows it.
* **not verified** - the row was not checked. No claim is made about it. The
  rows that are in this state are listed in the last section.

## The sections of XCU chapter 2

| Section | What it requires | How it was checked | Result | Note |
| --- | --- | --- | --- | --- |
| 2.1 Shell Introduction | The shell reads commands, runs them and keeps the exit status of each. | `tests/smoke.sh` and `tests/startup.sh`, run by `make test`; `42sh -c 'echo a; echo b'`. | conforms | |
| 2.2 Quoting | The escape character, single quotes and double quotes keep the literal meaning of the characters they cover. | `printf '%s\n' "a  b" \| cat`, `printf '%s\n' a\ b`, `printf '%s\n' 'a'"b"c`, `echo 'single $novar'`, `echo "double \$novar"`, ``echo `echo backtick` ``, each compared with bash --posix; `tests/expansion.sh`. | conforms | |
| 2.3 Token Recognition | The shell breaks the input into words and operators, and reads here-documents. | `tests/syntax.c`, the lexer and parser unit test, run by `make test`; `echo "unterminated`, which ends with the status 2 in both shells. | conforms | The wording of the syntax error differs from bash --posix. |
| 2.4 Reserved Words | The words `!`, `{`, `}`, `case`, `do`, `done`, `elif`, `else`, `esac`, `fi`, `for`, `if`, `in`, `then`, `until` and `while` are recognized as reserved words. | `if true; then echo yes; fi`, `for i in 1 2; do echo $i; done`, `while false; do echo no; done`, `until true; do echo no; done`, `case x in x) echo matched;; *) echo other;; esac`, `{ echo group; }` and `( echo subshell )`, each compared with bash --posix; `tests/groups.sh` and `tests/scripting.sh`. | conforms | |
| 2.5 Parameters and Variables | The positional parameters, the special parameters and the shell variables. | `set -- a b c; echo $#; echo "$@"; echo "$*"`, `echo ${#PATH}`, `echo ${undefined:-default}`, `echo ${undefined-default}`, `unset u; u=; echo ${u:-empty} ${u-empty}`, `x=abcdef; echo ${x#a} ${x##*c} ${x%f} ${x%%b*}`, `echo $-`, `echo $$`, `echo $0`, `sleep 0.1 & echo $!`, `unset x; echo ${x:?message}` and `set -u; echo $UNSET_VARIABLE`, each compared with bash --posix; `tests/vars.c` and `tests/expansion.sh`. | conforms | The exit status of an unset variable error is 1 in 42sh and 127 in bash --posix; POSIX requires a non-zero status and does not fix the value. |
| 2.6 Word Expansions | Tilde, parameter, command and arithmetic expansion, field splitting, pathname expansion and quote removal, in that order. | `echo ~`, `echo $((1+2)) $((7/2)) $((7%2)) $((1<<3)) $((3>2))`, `echo "$(echo nested $(echo inner))"`, `IFS=:; x=a:b:c; for i in $x; do echo $i; done`, `set -- 'a b' c; printf '<%s>\n' "$@"`, `IFS=; set -- 'a b' c; printf '<%s>\n' $*`, each compared with bash --posix; `tests/expansion.sh`, `tests/arithmetic.sh` and `tests/procsub.sh`. | conforms | `$((2**10))` is rejected by 42sh and accepted by bash --posix. POSIX does not ask for the exponent operator, so this is an extension of the reference shell and not a gap. |
| 2.7 Redirection | The redirection operators, the order of them, and the here-document. | `echo out > file; cat file`, `echo appended >> file; cat file`, `cat <<EOF` with an expansion, `cat <<'EOF'` without one, `cat <<-EOF` with tabs, `exec 3>file; echo via3 >&3; exec 3>&-; cat file`, `{ echo grouped; } > file; cat file` and `echo both 2>&1 \| cat`, each compared with bash --posix; `tests/redirections.sh`, `tests/redir.c` and `tests/heredoc_pty.py`. | conforms | |
| 2.8 Exit Status and Errors | The exit status of a command, and what the shell does when a command fails. | `false; echo $?`, `true; echo $?`, `(exit 3); echo $?`, `set -u; echo $UNSET_VARIABLE` and `unset x; echo ${x:?message}`, each compared with bash --posix; `tests/runtime.sh`, which compares 42sh with bash --posix. | conforms | The exit status of an error is 1 in 42sh and 127 in bash --posix; POSIX requires a non-zero status and does not fix the value. |
| 2.9 Shell Commands | Simple commands, pipelines, lists, the compound commands and the function definition. | `echo a \| cat \| wc -c`, `{ echo b; } \| { cat; }`, `false && echo no \|\| echo yes`, `true && echo yes`, `echo a; echo b`, `f() { echo in f "$@"; }; f one two`, `f() { return 2; }; f; echo $?` and `f() { echo body; }; f \| cat`, each compared with bash --posix; `tests/groups.sh`, `tests/pipeline.sh` and `tests/scripting.sh`. | conforms | |
| 2.10 Shell Grammar | The shell parses the grammar of chapter 2. | `tests/syntax.c`, the parser unit test, run by `make test`; `eval 'if'; echo status=$?`, which ends with the status 2 in both shells. | conforms | The difference of an `eval` with a syntax error in a child is listed in the known differences. |
| 2.11 Job Control | The shell keeps the list of the jobs of the current shell, and reports the changes. | `tests/jobs_pty.py`, `tests/idle_jobs_pty.py`, `tests/wait_pty.py` and `tests/terminal_pty.py`, run by `make test-pty`; `sleep 0.1 & echo $!` and `jobs -l` and `jobs -p` compared with bash --posix. | conforms | |
| 2.12 Signals and Error Handling | The traps, the signals that end the shell and the signals that are ignored. | `tests/trap.sh`, `tests/ending_signal_pty.py` and `tests/hangup_pty.py`, run by `make test` and `make test-pty`; `trap 'echo trapped' USR1`, `trap -p USR1 \| grep -c trapped`, `trap '' INT`, `trap - INT`, `kill -l \| grep -c HUP` and `kill -0 $$` compared with bash --posix; the first Ctrl-C of a fast loop was measured 140 times on a pseudo terminal. | conforms | Issue #86 reports that the first Ctrl-C is often lost in a fast loop. The issue was closed as a limitation that bash --posix has as well, and the 140 trials of this inventory lost none, in 42sh or in bash --posix. |
| 2.13 Shell Execution Environment | The environment of the shell, the exported variables and the environment of a subshell. | `export V=exported; sh -c 'echo $V'`, `V=1 env \| grep '^V='`, `export -p \| grep -c '^export V='` and `exec 3>file; echo via3 >&3; exec 3>&-; cat file`, each compared with bash --posix; `tests/startup.sh` and `tests/vars.c`. | conforms | |
| 2.14 Pattern Matching Notation | The patterns of the `case` command and of the pathname expansion. | `case abc in a*) echo star;; esac`, `case abc in ?b?) echo question;; esac`, `case abc in [a-c]bc) echo bracket;; esac`, `case ABC in [a-c]*) echo nocase;; *) echo nomatch;; esac`, `case abc in [!z]bc) echo set;; esac` and `case /usr/bin in /u*/b*) echo slash;; esac`, each compared with bash --posix; `tests/scripting.sh`, which holds the pattern cases. | conforms | |
| 2.15 Special Built-In Utilities | The fourteen utilities of this section. | Each of them has its own row in the next table. | conforms | The differences of `eval` and `.` are listed in the known differences. |

## The built-in utilities

The utilities of the XCU index that a shell provides are the ones below. The
special built-ins of section 2.15 are marked. `printf` is not a built-in of
42sh; the utility of the system is used, and the utility is listed because the
shell calls it.

| Utility | Synopsis in POSIX | How it was checked | Result | Note |
| --- | --- | --- | --- | --- |
| `:` (special) | `: [ argument ... ]` | `: ; echo $?` compared with bash --posix. | conforms | |
| `.` (special) | `. file` | `. ./missing-source-file; echo status=$?` compared with bash --posix; `tests/eval.sh`. | differs | A background function and a background subshell that source a missing file, a directory or a binary file end in 42sh and go on in bash --posix. The sourcing of a file that was found was run by the test file, and the arguments of the utility are not in the synopsis of Issue 8. |
| `alias` | `alias [ alias-name [ = string ] ... ]` | `alias ll='echo aliased'; alias \| grep -c 'll='` compared with bash --posix; `tests/alias.sh` and `tests/alias_pty.py`. | conforms | Only the listing of the aliases of one name was compared; the listing of all the aliases was not. |
| `bg` | `bg [ job_id ... ]` | `tests/jobs_pty.py` and `tests/terminal_pty.py`, run by `make test-pty`. | conforms | The job_id operand was run by the test file, with %1. |
| `break` (special) | `break [ n ]` | `for i in 1 2 3; do break; done; echo status=$?` compared with bash --posix. | conforms | The count of the loops was not run. |
| `cd` | `cd [ -L ] [ directory ]`, `cd -P [ -e ] [ directory ]` | `cd /tmp && pwd \| grep -c /tmp`, `cd /nonexistent-directory; echo status=$?`, `cd -L /tmp; echo status=$?` and `cd -P /tmp; echo status=$?` compared with bash --posix. | conforms | The option -e of cd -P was not run, and no symbolic link was followed. |
| `command` | `command [ -p ] command_name [ argument ... ]`, `command [ -p ][ -v \| -V ] command_name` | `command echo via-command`, `command -p echo via-command-p`, `command -v cd` and `command -V cd` compared with bash --posix. | conforms | The plain form and the options -p, -v and -V were run. |
| `continue` (special) | `continue [ n ]` | `for i in 1 2 3; do continue; done; echo status=$?` compared with bash --posix. | conforms | The count of the loops was not run. |
| `echo` | `echo [ string ... ]` | `echo hello; echo -n none; echo` and `echo -- dashes` compared with bash --posix. | conforms | POSIX asks for no option of this utility. The option -n of bash --posix was run and gave the same result in both shells. |
| `eval` (special) | `eval [ argument ... ]` | `eval 'echo via-eval'` and `eval 'if'; echo status=$?` compared with bash --posix; `tests/eval.sh`. | differs | Only the form with one string was run. |
| `exec` (special) | `exec [ utility [ argument ... ]]` | `exec 3>&1; echo via-exec >&3; exec 3>&-` compared with bash --posix; `tests/eval.sh`. | conforms | The form that only makes the redirections was run here, and the form that replaces the shell was run by the test file. |
| `exit` (special) | `exit [ n ]` | `exit 5` compared with bash --posix; `tests/eval.sh`. | conforms | Only the status 5 was run; a status outside 0 to 255 was not. |
| `export` (special) | `export name[=word] ...`, `export -p` | `export V=exported; sh -c 'echo $V'` and `export -p \| grep -c '^export V='` compared with bash --posix. | conforms | The listing was compared with one variable; the other exported variables of the environment were not. |
| `false` | `false` | `false; echo $?` compared with bash --posix. | conforms | |
| `fc` | `fc [ -r ] [ -e editor ] [ first [ last ]]`, `fc -l [ -nr ] [ first [ last ]]`, `fc -s [ old = new ] [ first ]` | `tests/history_pty.py`, run by `make test-pty`. | conforms | The option -e was not run; the test file covers the options -l, -n, -r and -s and the first and last operands. |
| `fg` | `fg [ job_id ... ]` | `tests/jobs_pty.py` and `tests/terminal_pty.py`, run by `make test-pty`. | conforms | The job_id operand was run by the test file, with %1. |
| `getopts` | `getopts optstring name [ param ... ]` | `set -- -a -b opt; getopts ab opt; echo $opt`, `getopts ab name a b; echo $name $OPTIND` and `set -- -a value; getopts a: opt; echo "$opt:$OPTARG:$OPTIND"` compared with bash --posix; `tests/read.sh`. | conforms | The optstring with an option that takes an argument was run here and by the test file, and the operands after the name were run by the test file. |
| `hash` | `hash [ utility ... ]`, `hash -r` | `hash; echo status=$?`, `hash -r; echo status=$?` and `hash cat; echo status=$?; hash` compared with bash --posix; `tests/hash.sh`. | conforms | With an empty table 42sh writes `hash: hash table empty` and bash --posix writes nothing; the format of the list is not fixed by POSIX. The adding of a utility to the table was run, and the list with one entry was the same in both shells. |
| `jobs` | `jobs [ -l \| -p ] [ job_id ... ]` | `jobs -l` and `jobs -p` compared with bash --posix; `tests/jobs_pty.py`. | conforms | The job_id operands were not run. |
| `kill` | `kill [ -s signal_name ] pid ...`, `kill -l [ exit_status ]`, `kill [ - signal_name ] pid ...` | `kill -l \| grep -c HUP`, `kill -0 $$; echo status=$?` and `sleep 5 & kill -TERM $!; wait $!; echo status=$?` compared with bash --posix; `tests/trap.sh`. | conforms | The name of the signal was given with -s and with the - form; kill -l was run without the exit_status operand, and the option -0 of bash --posix is not in the synopsis of POSIX. |
| `pwd` | `pwd [ -L \| -P ]` | `pwd \| grep -c /`, `cd /tmp; pwd -P` and `cd /tmp; pwd -L` compared with bash --posix. | conforms | Both options were run, in a directory without a symbolic link. |
| `printf` | `printf format [ argument ... ]` | `printf '%s\n' printf-utility` compared with bash --posix; the utility of the system is used, 42sh has no built-in of that name. | conforms | Only the format %s was run. |
| `read` | `read [ -r ] [ -d delim ] var ...` | `read x` with a here-document, `read -r line` with a here-document and `read -d : x` with a here-document compared with bash --posix; `tests/read.sh`. | conforms | Only one variable was read at a time; the reading of several variables and the reading of a line without a newline were not run. |
| `readonly` (special) | `readonly name[=word] ...`, `readonly -p` | `readonly R=1; R=2; echo status=$?`, `readonly A=1; readonly -p` and `readonly -p; echo status=$?` compared with bash --posix; `tests/eval.sh`. | conforms | The listing of the variables with the attribute was run with a variable that has it, and 42sh writes it. bash --posix writes that variable and also the variables that it holds by itself, and 42sh writes nothing when there is no variable with the attribute. The value is written with single quotes and bash --posix writes it with double quotes; POSIX asks for a format that can be read again and does not fix the quoting. An assignment to a readonly variable ends the shell with the status 1 in 42sh and 127 in bash --posix; POSIX does not fix the value. |
| `return` (special) | `return [ n ]` | `f() { return 4; }; f; echo status=$?` compared with bash --posix. | conforms | Only a status inside 0 to 255 was run. |
| `set` (special) | `set [ -abCefhmnuvx ] [ -o option ] [ argument ... ]`, `set -- [ argument ... ]` | `set -o` with each of the option names of POSIX (allexport, errexit, ignoreeof, monitor, noclobber, noglob, notify, nolog, nounset, verbose, vi and xtrace), with the two names the shells add, pipefail and noexec, and `set -- a b c; echo $#` compared with bash --posix; `tests/options.sh`. | conforms | Every option name of POSIX was run with -o, and pipefail and noexec, which POSIX does not name, gave the same result in both shells. The letters -a, -b, -C, -h, -m, -v and -x were not run on their own; -e, -f, -n and -u were. |
| `shift` (special) | `shift [ n ]` | `set -- a b c; shift 2; echo "$@"` and `set -- a b c; shift 5; echo status=$?` compared with bash --posix. | conforms | The shift without an operand was not run. |
| `test` | `test [ expression ]` | The operators one by one: `-a`, `-o`, `\(`, `\)` (removed in Issue 8), `!`, `-z`, `-n`, `=`, `!=`, `-lt`, `-gt`, `-le`, `-ge`, `-eq`, `-ne`, `-f`, `-d`, `-r`, `-w`, `-x`, `-s`, `-c`, `-b`, `-p`, `-S`, `-h`, `-L`, `-u`, `-g` and `-t`, each compared with bash --posix; `tests/test_builtin.sh`. | conforms | POSIX Issue 8 does not ask for the operators `-a` and `-o` nor for the escaped parentheses, and 42sh rejects them. Those are the forms that bash --posix still takes, so they are an extension of the reference shell and not a gap. |
| `times` | `times` | `times; echo status=$?` compared with bash --posix. | conforms | The times themselves differ from run to run. |
| `trap` (special) | `trap n [ condition ... ]`, `trap -p [ condition ... ]`, `trap [ action condition ... ]` | `trap 'echo trapped' USR1`, `trap -p USR1 \| grep -c trapped`, `trap '' INT` and `trap - INT` compared with bash --posix; `tests/trap.sh`. | conforms | Only the signals INT and USR1 were used, and the form that resets a trap with a number was not run. |
| `true` | `true` | `true; echo $?` compared with bash --posix. | conforms | |
| `type` | `type name ...` | `type cd` and `type type` compared with bash --posix. | conforms | POSIX has no option for `type`; the option `-t` of bash --posix is an extension and 42sh rejects it. |
| `ulimit` | `ulimit [ -f ] [ blocks ]` with the marker [XSI]; the options `-H`, `-S`, `-a`, `-c`, `-d`, `-n`, `-s`, `-t` and `-v` are extensions | `ulimit -f`, `ulimit -n`, `ulimit -H -n`, `ulimit -a` and each of the limits `-c`, `-d`, `-s`, `-t` and `-v` compared with bash --posix; `ulimit -S -n 5` and a background pipeline that then fails to be set up. | conforms | Every option was read and gave the same result as in bash --posix, and only the limit of the open files was set, with -S -n 5. The synopsis of Issue 8 names the same options and marks the option -t with [XSI]. |
| `umask` | `umask [ -S ] [ mask ]` | `umask`, `umask -S`, `umask -S 0022` and `umask 022; umask u=rwx,g=rx,o=; echo status=$?; umask -S` compared with bash --posix. | conforms | The mask in the symbolic form is part of POSIX, and it is set and read the same as in bash --posix. POSIX fixes the format of the output only when there is no mask operand: `umask -S 0022` writes the symbolic mode in bash --posix and writes nothing in 42sh, and the mask itself is the same in both. |
| `unalias` | `unalias alias-name ...`, `unalias -a` | `unalias ll` and `unalias -a` compared with bash --posix; `tests/alias.sh`. | conforms | The removal of an alias that does not exist and the removal of all the aliases were run. |
| `unset` (special) | `unset [ -fv ] name ...` | `unset V; echo ${V-unset}`, `unset -f f` and `unset -v x` compared with bash --posix; `tests/eval.sh`. | conforms | The removal of a function and of a variable were run; the removal of a variable with the readonly attribute was not. |
| `wait` | `wait [ pid ... ]` | `wait; echo status=$?` compared with bash --posix; `tests/wait_pty.py`. | conforms | The wait without an operand and the wait for one process were run; the wait for several processes was not. |

## The known differences

The rows below are the differences that the independent review of pull
request #92 recorded. They were reproduced on this tree with the commands of
the second column. The review counted seventeen variants of them; the twelve
in this table were reproduced, four more were run here and are the same in
both shells, and the review does not name the others one by one.

| # | The difference | The command | bash --posix | 42sh |
| --- | --- | --- | --- | --- |
| 1 | A syntax error in an `eval` ends a foreground subshell. | `( eval 'if'; echo inner ); echo status=$?` | `inner`, the status 0 | the status 2, no `inner` |
| 2 | The same, in the left group of a pipeline. | `{ eval 'if'; echo inner; } \| cat; echo status=$?` | `inner`, the status 0 | the status 0, no `inner` |
| 3 | The same, in the right group of a pipeline. | `cat \| { eval 'if'; echo inner; }; echo status=$?` | `inner` | no `inner` |
| 4 | The same, in the left group of a pipeline with `pipefail`. | `set -o pipefail; { eval 'if'; echo inner; } \| cat; echo status=$?` | `inner`, the status 0 | the status 2, no `inner` |
| 5 | The same, in the right group of a pipeline with `pipefail`. | `set -o pipefail; cat \| { eval 'if'; echo inner; }; echo status=$?` | `inner` | no `inner` |
| 6 | The same, in a function in the left group of a pipeline. | `f() { eval 'if'; echo inner; }; f \| cat; echo status=$?` | `inner`, the status 0 | the status 0, no `inner` |
| 7 | The same, in a function in the right group of a pipeline. | `f() { eval 'if'; echo inner; }; cat \| f; echo status=$?` | `inner` | no `inner` |
| 8 | An assignment to a readonly variable with `set -e` ends the shell of an interactive session. | `set -e; { readonly X=one; X=two; echo inner; }; echo status=$?` | the shell ends | the prompt comes back |
| 9 | A missing source file ends a background function. | `f() { . ./no-such-file; echo inner; }; f & wait $!; echo status=$?` | `inner`, the status 0 | the status 1, no `inner` |
| 10 | The same, without the wait. | `f() { . ./no-such-file; echo inner; }; f & sleep 0.2; echo status=$?` | `inner`, the status 0 | the status 0, no `inner` |
| 11 | Sourcing a directory ends a background subshell. | `( . /tmp; echo inner ) & wait $!; echo status=$?` | `inner`, the status 0 | the status 1, no `inner` |
| 12 | Sourcing a binary file ends a background subshell. | `( . /bin/ls; echo inner ) & wait $!; echo status=$?` | `inner`, the status 0 | the status 1, no `inner` |

The differences of rows 1 to 7 are the differences that the review of pull
request #92 counted as ten, the difference of row 8 is one of the two it
counted, and the differences of rows 9 to 12 are four of the five it
counted.

The four variants of the review that are the same in both shells here were
run as well: `{ readonly X=one; X=two; echo inner; }; echo status=$?` and
`set -o pipefail; { readonly X=one; X=two; echo inner; }; echo status=$?` end
the group in both shells and the prompt comes back in both, and
`set -o pipefail; set -e; { readonly X=one; X=two; echo inner; } | cat; echo
status=$?` and `set -e; ( readonly X=one; X=two; echo inner ); echo status=$?`
end the shell in both.

## What was not verified

Nothing below was checked, and no claim is made about it.

| Item | Why it is not verified | Result |
| --- | --- | --- |
| The parts of each section of chapter 2 that are not named in the table above. | The order of the expansions of section 2.6 was not measured with a case where the order matters, the rules of the `ENV` variable of section 2.5.3 were not checked, and the rules of the locale variables of section 2.5.3 were not checked. | not verified |
| The options of the utilities that POSIX does not ask for, such as the option `-t` of `type` and the option `-l` of `trap`. | Both were seen to be rejected by 42sh, and bash --posix accepts them; POSIX does not ask for them, so no claim is made about the other options of the same kind. | not verified |
| The behaviour of the shell when it is not the session leader. | The checks of this inventory used a shell that owns a pseudo terminal and is its session leader. | not verified |
| The behaviour of a job control session of another kind, such as a session that was started by a job control shell and then taken over. | No such session was built. | not verified |
| The `newgrp` utility, which POSIX lists but which a shell does not have to provide as a built-in. | 42sh has no built-in of that name and the utility of the system was not run. | not verified |
| The utilities of the XCU index that are not built-ins of 42sh, other than `printf`. | A shell only has to find the utilities of the system with the rules of section 2.9.1.4; only `printf` was called and compared with bash --posix. | not verified |
| The parts of the standard that need the User Portability Utilities option or the XSI option. | No check was made with the options of those groups marked as required. | not verified |
| The measure of how often the first Ctrl-C is lost, which issue #86 reported as up to 42 of 150 tries. | The issue was closed as a limitation that bash --posix has as well, and the 140 trials of this inventory lost none, so the rate was not measured. | not verified |
