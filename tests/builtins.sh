#!/bin/sh
set -eu
shell=$1
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
mkdir -p "$work/missing"
out=$("$shell" -c 'echo -n X; echo " Y"; type echo')
test "$out" = 'X Y
echo is a shell builtin'
out=$("$shell" -c "echo ready; exit 17; echo unreachable") && exit 1
test "$?" -eq 17
test "$out" = ready
status=0
out=$("$shell" -c 'echo before; exit 1 2; echo unreachable' 2>"$work/missing/exit-error") || status=$?
test "$status" -ne 0
test "$out" = before
test -s "$work/missing/exit-error"
status=0
out=$("$shell" -c 'sleep 0 & wait $!; printf "status=%s\\n" "$?"') || status=$?
test "$status" -eq 0
test "$out" = 'status=0'
status=0
out=$("$shell" -c 'wait 99999999') || status=$?
test "$status" -eq 127
status=0
out=$("$shell" -c 'sleep 30 & pid=$!; kill "$pid"; wait "$pid"') || status=$?
test "$status" -eq 143
status=0
out=$("$shell" -c 'sleep 0 & pid=$!; wait "$pid"; wait "$pid"' 2>/dev/null) || status=$?
test "$status" -eq 127
status=0
out=$("$shell" -c 'sleep 0 & wait; printf "status=%s\\n" "$?"') || status=$?
test "$status" -eq 0
test "$out" = 'status=0'
test "$("$shell" -c 'type wait')" = 'wait is a shell builtin'
test "$("$shell" -c 'echo "[$!]"')" = '[]'
test "$("$shell" -c 'printf "%s" "${!:-x}"')" = x
out=$("$shell" -c '( /bin/sh -c "sleep 0.3; echo in" & wait; echo out )')
test "$out" = 'in
out'
out=$("$shell" -c '( /bin/sh -c "exit 4" & wait $!; echo $? )')
test "$out" = 4
out=$("$shell" -c 'x=$(/bin/sh -c "sleep 0.2; exit 5" & wait $!; echo $?); echo $x')
test "$out" = 5
known() {
    out=$("$shell" -c "$1" 2>/dev/null) || true
    if [ "$out" != "$2" ]; then
        printf 'builtins: %s\nwant: %s\ngot: %s\n' "$1" "$2" "$out" >&2
        exit 1
    fi
}
start='sh -c "exit 9" & p=$!; sh -c "exit 8" & q=$!'
known "$start; wait \$p; echo \$?; wait \$p; echo \$?; wait \$q; echo \$?" '9
127
8'
known "$start; wait \$q \$p; echo \$?; wait \$q; echo \$?" '9
127'
known "$start; wait \$p \$p; echo \$?" 127
known "$start; wait; echo \$?; wait \$p; echo \$?" '0
127'
known "$start; wait %1; echo \$?; wait \$p; echo \$?; wait \$q; echo \$?" '9
127
8'
known "$start; sleep 0.3; jobs >/dev/null; wait \$p; echo \$?; wait \$q; echo \$?" '127
127'
known "$start; sleep 0.3; jobs %1 >/dev/null; wait \$p; echo \$?; wait \$q; echo \$?" '127
8'
known "$start; sleep 0.3; jobs -l %1 >/dev/null; wait \$p; echo \$?" 127
known "$start; sleep 0.3; jobs -p >/dev/null; wait \$p; echo \$?" 9
known "$start; sleep 0.3; x=\$(jobs); wait \$p; echo \$?" 9
known "$start; (wait \$p; echo \$?); wait \$p; echo \$?" '127
9'
known "sleep 5 & p=\$!; jobs >/dev/null; kill \$p; wait \$p; echo \$?; wait \$p; echo \$?" '143
127'
known 'sleep 0.3 | sh -c "exit 4" & p=$!; wait $p; echo $?; jobs; wait $p; echo $?' '4
127'
known 'trap : USR1; sh -c "sleep 0.5; exit 5" & p=$!; (sleep 0.2; kill -USR1 $$) &
wait $p; [ $? -gt 128 ] && echo interrupted; wait $p; echo $?; wait $p; echo $?' 'interrupted
5
127'
# Every kind of child shell waits for its own children.
for list in '( %s )' '{ %s; } | cat' '{ %s; } & wait'; do
    text=$(printf "$list" '/bin/sh -c "sleep 0.1; echo in; exit 3" & wait $!; echo $?')
    test "$("$shell" -c "$text")" = 'in
3'
done
test "$("$shell" -c 'sleep 0 & p=$!; (test "$!" = "$p" && echo same)')" = same
# A child that ended with 130 does not end the wait for the rest.
test "$("$shell" -c '/bin/sh -c "exit 130" & a=$!
/bin/sh -c "sleep 0.2; echo last; exit 5" & c=$!
wait $a; echo $?; wait $a $c; echo $?')" = '130
last
5'
# Temporary assignments see the last background process, and so does the command.
test "$("$shell" -c 'sleep 0 & p=$!; saved=$! /bin/sh -c '\''echo "$saved"'\'' | grep -cx "$p"
a=1 b=$! c=2 /bin/sh -c '\''echo "$b"'\'' | grep -cx "$p"; a=1 wait $!; echo $?')" = '1
1
0'
status=0
"$shell" -c 'wait 1' >"$work/wait-out" 2>"$work/wait-error" || status=$?
test "$status" -eq 127
test -s "$work/wait-error"
status=0
"$shell" -c 'wait abc' >"$work/wait-out" 2>"$work/wait-error" || status=$?
test "$status" -eq 1
test -s "$work/wait-error"
status=0
"$shell" -c 'wait %9' >"$work/wait-out" 2>"$work/wait-error" || status=$?
test "$status" -eq 127
test -s "$work/wait-error"
out=$("$shell" -c 'X=internal; export X; /bin/sh -c '\''printf "%s" "$X"'\''; unset X; printf "[%s]" "${X}"')
test "$out" = 'internal[]'
test "$("$shell" -c 'cd /; /bin/pwd')" = /
error=$("$shell" -c 'cd /no/such/dir' 2>&1) && exit 1
case $error in "42sh: cd: /no/such/dir: "*) ;; *) exit 1;; esac
test "$("$shell" -c 'ZZ42_TEST=present; set' | grep '^ZZ42_TEST=')" = "ZZ42_TEST='present'"
test "$("$shell" -c 'HOME=/; HOME=/tmp cd; printf "%s:%s" "${HOME}" "${PWD}"')" = /:/private/tmp ||
    test "$("$shell" -c 'HOME=/; HOME=/tmp cd; printf "%s:%s" "${HOME}" "${PWD}"')" = /:/tmp
mkdir -p "$work/physical/deep" "$work/named"
ln -s "$work/physical/deep" "$work/link"
test "$("$shell" -c "cd -L '$work/link/..'; printf '%s' \"\${PWD}\"")" = "$work"
test "$("$shell" -c "cd -P '$work/link/..'; printf '%s' \"\${PWD}\"")" = "$(cd "$work/physical" && pwd -P)"
test "$("$shell" -c "CDPATH='$work' cd named")" = "$work/named"
test "$("$shell" -c "echo first >'$work/out'; echo second")" = second
test "$(cat "$work/out")" = first
test "$("$shell" -c 'echo first >&- || echo recovered')" = recovered
test "$("$shell" -c 'export Z_42_UNSET_FIXTURE; export -p' | grep '^export Z_42_UNSET_FIXTURE')" = 'export Z_42_UNSET_FIXTURE'
"$shell" -c "export Z_42_UNSET_FIXTURE; /usr/bin/env" >"$work/env"
if grep '^Z_42_UNSET_FIXTURE=' "$work/env"; then
    exit 1
fi
status=0
"$shell" -c "exit 7 >'$work/no-such/out'; echo BAD" >"$work/exit" 2>"$work/error" || status=$?
test "$status" = 1
test ! -s "$work/exit"
# The colon builtin succeeds whatever its arguments, and it accepts redirections.
test "$("$shell" -c ':; echo $?')" = 0
test "$("$shell" -c 'false; : a b c; echo $?')" = 0
test "$("$shell" -c 'false; : $((1/1)) x; echo $?')" = 0
test "$("$shell" -c 'type :')" = ': is a shell builtin'
"$shell" -c ": >'$work/colon-file'"
test -f "$work/colon-file"
# The tests below change directory, so they need the shell's absolute path.
case $shell in
    /*) ;;
    *) shell=$PWD/$shell ;;
esac
# With no PWD in the environment, the shell finds the current directory.
expected=$(cd "$work" && pwd -P)
test "$(cd "$work" && env -i "$shell" -c 'printf "%s" "$PWD"')" = "$expected"
# A PWD that does not name the current directory is replaced.
test "$(cd "$work" && env -i PWD=/nonexistent "$shell" -c 'printf "%s" "$PWD"')" = "$expected"
test "$(cd "$work" && env -i PWD=relative "$shell" -c 'printf "%s" "$PWD"')" = "$expected"
test "$(cd "$work" && env -i PWD=/ "$shell" -c 'printf "%s" "$PWD"')" = "$expected"
# A PWD that names the current directory is kept.
test "$(cd "$work" && env -i PWD="$work" "$shell" -c 'printf "%s" "$PWD"')" = "$work"

# The editing modes, which also a shell without a terminal knows, among the options.
modes() {
    grep -E '(emacs|vi)([[:blank:]]|$)' | tr -s ' \t' ' '
}
test "$("$shell" -c 'set -o; set -o vi; set -o; set -o readline; set -o' | modes)" = 'emacs on
vi off
emacs off
vi on
emacs on
vi off'
test "$("$shell" -c 'set -o vi; set +o' | modes)" = 'set +o emacs
set -o vi'
for mode in vi emacs; do
    commands=$("$shell" -c "set -o $mode -o noglob; set +o")
    for before in vi emacs; do
        test "$("$shell" -c "set -o $before
$commands
set +o")" = "$commands"
    done
done
test "$("$shell" -c '(set -o nothing) 2>/dev/null; echo "${?}"; (set -Z) 2>/dev/null; echo "${?}"')" = '2
2'
test "$("$shell" -c '(set -o vi); x=$(set -o vi); set +o vi; set +o' | modes)" = 'set -o emacs
set +o vi'
# true, false, pwd, umask, times and ulimit, compared with Bash where Bash is POSIX.
nonzero() {
    if "$shell" -c "$1" >/dev/null 2>&1; then
        printf 'Expected a failure for %s\n' "$1" >&2
        exit 1
    fi
}
compare() {
    theirs=0 ours=0
    bash --posix -c "$1" >/dev/null 2>&1 || theirs=$?
    "$shell" -c "$1" >/dev/null 2>&1 || ours=$?
    if [ "$ours" -ne "$theirs" ]; then
        printf 'Unexpected status %s, expected %s for %s\n' "$ours" "$theirs" "$1" >&2
        exit 1
    fi
}
compare_out() {
    theirs=$(bash --posix -c "$1" 2>/dev/null) && theirs_status=0 || theirs_status=$?
    ours=$("$shell" -c "$1" 2>/dev/null) && ours_status=0 || ours_status=$?
    if [ "$ours" != "$theirs" ] || [ "$ours_status" -ne "$theirs_status" ]; then
        printf 'Unexpected output or status for %s\n' "$1" >&2
        exit 1
    fi
}
test "$("$shell" -c 'true; echo $?; false; echo $?; true x y; echo $?; false a; echo $?')" = '0
1
0
1'
mkdir "$work/real"
ln -s real "$work/alias"
test "$(cd "$work/alias" && "$shell" -c 'pwd')" = "$work/alias"
test "$(cd "$work/alias" && "$shell" -c 'pwd -L')" = "$work/alias"
test "$(cd "$work/alias" && "$shell" -c 'pwd -P')" = "$(cd "$work/real" && pwd -P)"
nonzero 'pwd -x'
compare_out 'umask; umask -S; umask 027; umask; umask -S; umask u=rwx,g=rx,o=; umask; umask g+w; umask; umask a=r; umask'
test "$("$shell" -c 'umask 0777; umask u=r,g=,o=u; umask -S')" = 'u=r,g=,o='
compare 'umask 9'
compare 'umask -x'
compare 'umask u=q'
test "$("$shell" -c 'times' | grep -c -E '^[0-9]+m[0-9]+\.[0-9]{3}s [0-9]+m[0-9]+\.[0-9]{3}s$')" = 2
compare 'times'
compare_out 'ulimit -n 100; ulimit -n; ulimit -Sn; ulimit -Hn'
compare_out 'ulimit -S -n 50; ulimit -n; ulimit -Hn'
compare_out 'ulimit -c 0; ulimit -c'
# -x is a real option of Linux Bash (file locks), so use a letter that no Bash has.
compare 'ulimit -@'
compare 'ulimit -n 99999999999'
test "$("$shell" -c 'ulimit -a' | grep -c '(')" -ge 6
# A shell started in a directory that was removed still runs its command or script.
test "$(mkdir "$work/gone" && cd "$work/gone" && rmdir "$work/gone" && "$shell" -c 'echo ran')" = ran
test "$(mkdir "$work/gone2" && cd "$work/gone2" && rmdir "$work/gone2" && echo 'echo ran-stdin' | "$shell")" = ran-stdin
# A write that fails in umask, times or ulimit does not spoil the redirections after it.
for builtin in umask times 'ulimit -n'; do
    rm -f "$work/after"
    "$shell" -c "trap '' PIPE; { sleep 0.2; $builtin; echo one >'$work/after'; } | true" >/dev/null 2>&1 || true
    test -f "$work/after"
done
status=0
"$shell" -c 'type echo 1>&-' 2>"$work/type-error" || status=$?
test "$status" = 1
grep -q 'write error' "$work/type-error"
! grep -q 'not found' "$work/type-error"
status=0
"$shell" -c 'command -v echo 1>&-' 2>"$work/command-error" || status=$?
test "$status" = 1
grep -q 'write error' "$work/command-error"
! grep -q 'not found' "$work/command-error"
