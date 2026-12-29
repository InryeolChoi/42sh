#!/bin/sh
# eval, dot, exec, command and readonly, PPID and LINENO. The expected results
# are those of bash --posix or dash, unless a comment says otherwise.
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
check() {
    printf '%s\n' "$1" >script
    "$shell" script >out 2>err </dev/null || echo "status $?" >>out
    if [ "$(cat out)" != "$2" ]; then
        printf 'eval: %s\nwant: %s\ngot:  %s\n' "$1" "$2" "$(cat out)" >&2
        cat err >&2
        exit 1
    fi
    count=$((count + 1))
}

echo 'V=sourced' >lib
echo 'echo "$#$1"; shift' >args
echo 'echo one; return 4; echo no' >returns
echo break >breaks
printf 'echo one\n)\n' >wrong
printf 'echo $LINENO\n\necho $LINENO\n' >lines
echo '. ./self' >self
: >empty
mkdir directory

check 'x=1; eval "x=2;" "echo" "\$x"; echo $x' '2
2'
check 'false; eval; echo $?; false; eval "echo \$?"; eval false; echo $?' '0
1
1'
check 'for i in 1 2; do eval break; done; f() { eval "return 3"; echo no; }; f; echo $i$?' 13
check 'eval ")"; echo no' 'status 2'
check 'command eval ")"; echo $?' 2
check 'eval "echo a; echo b" | cat; eval "cat <<E
in
E"' 'a
b
in'
check 'f() { eval f; }; f; echo no' 'status 1'

check '. ./lib; echo $V $#; . ./empty; echo $?' 'sourced 0
0'
# Arguments are those of the script only.
check 'set 1 2; . ./args; echo $#$1; . ./args p q r; echo $#$1' '21
12
3p
12'
check '. ./returns; echo $?; for i in 1 2; do . ./breaks; done; echo $i' 'one
4
1'
check 'PATH=$PWD:$PATH; . lib; echo $V' sourced
check '. lib; echo no' 'status 1'
check '. ./nofile; echo no' 'status 1'
check '. ./directory; echo no' 'status 1'
check 'command . ./nofile; echo $?' 1
check '. ./wrong; echo no' 'one
status 2'
check '. ./self; echo no' 'status 1'

check 'exec echo a; echo no' a
check 'v=1 exec sh -c "echo \$v"' 1
check '(exec nosuch; echo no); echo $?; exec ./lib; echo no' '127
status 126'
check 'exec 3>new 4>&3; echo a >&4; exec 3>&- 4>&-; cat new; { echo b >&3; } 2>err2; echo $?' 'a
1'
check '{ exec 3>new; } 2>err2; echo a >&3; cat new' a
check 'exec 3>&1 >new; echo b; exec >&3 3>&-; echo a; cat new' 'a
b'
check 'exec 3<nofile; echo no' 'status 1'
check 'command exec 3<nofile; echo $?' 1
check 'exec 3<lib; exec <&3; cat; exec; echo $?' 'V=sourced
0'
check 'exec 3< <(echo a); cat <&3' a
echo 'echo a' >commands
test "$(printf 'exec <commands\necho no\n' | "$shell")" = a

check 'echo() { printf no; }; command echo a; command command echo b' 'a
b'
check 'cat() { echo no; }; PATH=/nowhere; command -p cat lib; command cat lib; echo $?' 'V=sourced
127'
# One that is not found is enough for a status of 1.
check 'f() { :; }; alias q="a b"; command -v if f echo q ./nofile nosuch; echo $?' "if
f
echo
alias q='a b'
1"
check 'command -v sh | grep -c "^/.*/sh\$"; command -V if; type { nosuch; echo $?' '1
if is a shell keyword
{ is a shell keyword
1'
check 'v=1 command export w=$HOME" "x; echo "[$v]"; command -x; echo $?' '[]
2'
check 'command; echo $?; command exit 3; echo no' '0
status 3'

check 'readonly x=1 y; readonly -p; (x=2; echo no); echo "$x ${y-unset}"' "readonly x='1'
readonly y
1 unset"
for command in 'x=2' 'x=2 true' 'x=2 command true' 'for x in 2; do echo no; done' 'unset x' \
    'export x=2' 'readonly x=2' 'echo $((x = 2))' 'echo $((x++))' 'readonly z; echo ${z:=2}' \
    'readonly 1a' 'export 1a' 'set -Z'; do
    if "$shell" -c "readonly x=1; $command; echo no" >out 2>err; then
        echo "eval: $command: no failure" >&2
        exit 1
    fi
    test ! -s out
    test -s err
    count=$((count + 1))
done
check 'readonly x=1; command unset x; echo $x$?; echo a | { read x; test $? -gt 1 && echo $x; }' '11
1'
check 'readonly x=1; export x; env | grep ^x=; x=2 env; echo no' 'x=1
status 1'
check 'x="a b"; readonly y=$x; echo "$y"' 'a b'

check 'test $PPID -gt 1 && (test $PPID -gt 1) && echo a; env | grep PPID' 'a
status 1'
check 'echo $LINENO
f() {
echo $LINENO
}
f; f
eval "echo \$LINENO"; echo "$(echo $LINENO)" a \
$LINENO
cat <<E
$LINENO
E
. ./lines
for i in 1; do

echo $LINENO $((LINENO + 1)); done' '1
3
3
6
6 a 6
8
1
3
14 15'
echo "eval: $count cases passed"
