#!/bin/sh
# trap and kill. The expected results are those of bash --posix and dash, unless
# a comment says otherwise.
set -eu
case $1 in
    /*) shell=$1 ;;
    *) shell=$PWD/$1 ;;
esac
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
cd "$work"
count=0

# Run a script and compare its output, with "status N" behind it unless that is 0.
# Signals that the caller ignores could not be trapped, so they are reset.
check() {
    printf '%s\n' "$1" >script
    python3 -c '
import os, signal, sys
for number in (signal.SIGHUP, signal.SIGINT, signal.SIGQUIT, signal.SIGTERM):
    signal.signal(number, signal.SIG_DFL)
os.execv(sys.argv[1], sys.argv[1:])' "$shell" script >out 2>err </dev/null \
        || echo "status $?" >>out
    if [ "$(cat out)" != "$2" ]; then
        printf 'trap: %s\nwant: %s\ngot:  %s\n' "$1" "$2" "$(cat out)" >&2
        cat err >&2
        exit 1
    fi
    count=$((count + 1))
}

# The end of the shell and of subshells
check 'trap "echo bye" EXIT; echo a' 'a
bye'
check 'trap "echo bye; exit 5" 0; exit 3' 'bye
status 5'
check 'trap "echo \$?; false" EXIT; (exit 4)' '4
status 4'
check 'trap "exit" EXIT; exit 6' 'status 6'
check 'trap "echo a" EXIT; trap - EXIT; echo b' 'b'
check 'trap "echo a" EXIT; (trap "echo c" EXIT; echo b)' 'b
c
a'
check 'trap "echo a" EXIT; x=$(echo b); echo $x; echo d | cat; (exit 2); echo $?' 'b
d
2
a'
check 'x=$(trap "echo c" EXIT; echo b); echo $x' 'b c'
check '(trap "echo c" EXIT; exit 3) | cat' 'c'
check '(trap "echo c" EXIT; sleep 0)' 'c'
check 'trap "echo a" EXIT; exec echo b' 'b'
check 'trap "echo a" EXIT; ${x?}; echo no' 'a
status 1'
check 'trap "echo a" EXIT; eval ")"; echo no' 'a
status 2'
check 'trap "trap \"echo in\" EXIT; echo out" EXIT' 'out'
check 'x=1; trap "echo \$x" EXIT; x=3' '3'

# Signals
check 'trap "echo t \$?; false" TERM; (exit 3); kill $$; echo $?' 't 0
0'
check 'trap "" TERM; kill $$; sh -c "kill \$\$; echo in"; echo a' 'in
a'
check 'trap "echo t" TERM; sh -c "kill \$\$; echo no"; echo $?' '143'
check 'trap "echo t" TERM; trap - TERM; kill $$; echo no' 'status 143'
check 'trap "echo t" TERM; (kill $$; sleep 0.2; echo in); echo a' 'in
t
a'
check 'trap "exit 9" TERM; kill $$; echo no' 'status 9'
check 'trap "echo x; return 4" TERM; f() { kill $$; echo no; }; f; echo $?' 'x
4'
check 'trap "break" TERM; while true; do kill $$; echo no; done; echo a' 'a'
check 'trap "echo t; trap - TERM" TERM; kill $$; echo a; kill $$; echo no' 't
a
status 143'
check 'trap "echo 1; kill -USR2 $$; echo 2" USR1; trap "echo 3" USR2; kill -USR1 $$; echo a' '1
3
2
a'
check 'trap "echo t" USR1; (sleep 0.2; kill -USR1 $$) & sleep 0.5; echo a' 't
a'
check 'trap "echo t" TERM; (sleep 0.2; kill $$) & sleep 0.5' 't'
check 'trap "echo t" TERM; exec sh -c "kill \$\$; echo no"' 'status 143'
check 'trap "" TERM; exec sh -c "kill \$\$; echo yes"' 'yes'
check 'trap "" TERM; (trap - TERM; sh -c "kill \$PPID"; echo no); echo $?' '143'
check 'trap "echo t)" TERM; echo a' 'a'

# A signal ends wait, except that of a child
check 'trap "echo t" USR1; sleep 1 & p=$!; (sleep 0.3; kill -USR1 $$) & wait $p; [ $? -gt 128 ] && echo sig' 't
sig'
check 'trap "" USR1; sleep 0.5 & (sleep 0.1; kill -USR1 $$) & wait; echo $?' '0'
check 'trap "echo t" CHLD; sleep 0.2 & wait $! ; trap - CHLD; echo $? >/dev/null' 't'

# The action for the end also runs when a signal without one ends the shell
for signal in 1 2 15; do
    check "trap 'echo bye' EXIT; kill -$signal \$\$; echo no" "bye
status $((128 + signal))"
done
check 'trap "echo bye" EXIT; (sleep 0.3; kill $$) & sleep 5; echo no' 'bye
status 143'
check 'trap "echo bye" EXIT; (sleep 0.3; kill $$) & sleep 5 & wait $!; echo no' 'bye
status 143'
check 'trap "echo bye" EXIT; (sleep 0.3; kill $$) >o & x=$(sleep 5); echo no' 'bye
status 143'
check 'trap "echo bye" EXIT; (sleep 0.3; kill $$) & while :; do :; done' 'bye
status 143'
check 'trap "echo bye; exit 3" EXIT; kill $$' 'bye
status 143'
check 'trap "echo bye; kill $$; echo no" EXIT; kill $$' 'bye
status 143'
check 'trap "echo bye" EXIT; { kill $$; } >o; echo no' 'bye
status 143'
check 'trap "echo bye" EXIT; trap "echo t" TERM; kill $$; trap - TERM; kill $$; echo no' 't
bye
status 143'
check 'trap "echo bye" EXIT; trap "" TERM; kill $$; echo on' 'on
bye'
check 'trap "echo bye" EXIT; trap - EXIT; kill $$; echo no' 'status 143'
check 'trap "echo bye" EXIT; (sh -c "kill \$PPID"; echo no); echo $?' '143
bye'
check '(trap "echo in" EXIT; sh -c "kill \$PPID"; echo no); echo $?' 'in
143'
check '(trap "echo in" EXIT) >o; cat o' 'in'

# A background job still ignores the keyboard
check 'trap "echo t" INT; sleep 0.3 & sh -c "kill -INT $!"; wait $!; echo $?' '0'
check 'trap "echo t" INT QUIT; (sh -c "kill -INT \$PPID; kill -QUIT \$PPID"; echo in) & wait $!; echo $?' 'in
0'
check 'trap "echo t" INT; trap - INT; (sh -c "kill -INT \$PPID"; echo no); echo $?' '130'

# Listing and arguments
check 'trap "echo it\"s" INT TERM; trap "" QUIT; trap "a" EXIT; trap; trap - EXIT' 'trap -- '\''a'\'' EXIT
trap -- '\''echo it"s'\'' INT
trap -- '\'''\'' QUIT
trap -- '\''echo it"s'\'' TERM'
check 'trap "echo t" TERM; s=$(trap); trap - TERM; eval "$s"; trap' 'trap -- '\''echo t'\'' TERM'
check 'trap "echo t" TERM; (trap "echo u" INT; trap)' 'trap -- '\''echo u'\'' INT'
check 'trap "" TERM; (trap "echo u" INT; trap)' 'trap -- '\''echo u'\'' INT
trap -- '\'''\'' TERM'
check 'trap "echo t" term; trap; trap 15; trap; echo $?' 'trap -- '\''echo t'\'' TERM
0'
check 'trap "x" NOPE; echo $?' '1'
check 'trap "echo t" INT; trap 2 15; trap; echo $?' '0'

check 'trap "" INT; trap -p INT TERM EXIT' 'trap -- '\'''\'' INT
trap -- - TERM
trap -- - EXIT'
check 'saved=$(trap -p INT TERM); trap "echo t" INT TERM; eval "$saved"; trap; trap -p INT' 'trap -- - INT'
check 'trap "echo t" TERM; saved=$(trap -p); trap - TERM; trap "echo u" INT; eval "$saved"; trap' 'trap -- '\''echo t'\'' TERM'
check 'trap "echo t" TERM; (trap -p TERM INT)' 'trap -- '\''echo t'\'' TERM
trap -- - INT'
ignored=$(trap '' USR1; "$shell" -c 'trap -p USR1')
if [ "$ignored" != "trap -- '' USR1" ]; then
    printf 'trap: ignored since the start\ngot:  %s\n' "$ignored" >&2
    exit 1
fi

# kill
check 'kill -l 15; kill -l 143' 'TERM
TERM'
check 'kill 99999999; echo $?; kill; echo $?; kill -0 $$; echo $?; kill -s 0 $$; echo $?' '1
2
0
0'
check 'for s in "" -9 -KILL "-s kill" --; do sleep 9 & kill $s $!; wait $!; echo $?; done' '143
137
137
137
143'
check 'sleep 9 & kill %1; wait $!; echo $?' '143'
check 'sleep 9 | sleep 9 & kill %1; wait $!; echo $?' '143'
check 'sleep 9 & kill $! 99999999; echo $?; wait' '1'
check 'kill -s NOPE $$; echo $?; kill x; echo $?; kill %3; echo $?' '1
1
1'

check 'trap "echo resize" WINCH; trap -p WINCH; kill -s WINCH "$$"; kill -WINCH $$; echo end' \
    "trap -- 'echo resize' WINCH
resize
resize
end"
check 'kill -s WINCH $$; trap "" WINCH; kill -WINCH $$; trap; echo end' "trap -- '' WINCH
end"
check 'kill -l | grep -cw WINCH' 1
winch=$(python3 -c 'import signal; print(int(signal.SIGWINCH))')
check "kill -l $winch; kill -l $((128 + winch))" 'WINCH
WINCH'
printf 'trap: %s cases passed\n' "$count"
