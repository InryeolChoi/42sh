#!/bin/sh
# The options of set, >| and <>. The expected results are those of bash --posix or
# dash. Where these give different numbers for an error, it is 1.
set -eu
case $1 in
    /*) shell=$1 ;;
    *) shell=$PWD/$1 ;;
esac
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
count=0

# Run a script in an empty directory and compare its output, with "status N" behind
# it unless that is 0.
check() {
    mkdir "$work/$count"
    cd "$work/$count"
    printf '%s\n' "$1" >../script
    "$shell" ../script >../out 2>../err </dev/null || echo "status $?" >>../out
    compare ../out "$@"
}

# The same for what is written to the standard error.
check_trace() {
    mkdir "$work/$count"
    cd "$work/$count"
    printf '%s\n' "$1" >../script
    "$shell" ../script >../err 2>../out </dev/null || :
    compare ../out "$@"
}

compare() {
    if [ "$(cat "$1")" != "$3" ]; then
        printf 'options: %s\nwant: %s\ngot:  %s\n' "$2" "$3" "$(cat "$1")" >&2
        cat ../err >&2
        exit 1
    fi
    count=$((count + 1))
}

check 'set -e; ! true; echo a' 'a'
check 'set -e; (exit 3) || echo $?' '3'
check 'set -e; nosuch; echo no' 'status 127'
check 'set -e; true </none; echo no' 'status 1'
check 'set -e; { true; } </none; echo no' 'status 1'
check 'set -e; trap "echo \$?" EXIT; (exit 5)' '5
status 5'
check 'set -e; true & wait; echo a' 'a'
check 'set -e; test 1 = 2; echo no' 'status 1'
check 'set -e; cd /none; echo no' 'status 1'
check 'set -e; f() { return 3; }; f; echo no' 'status 3'
check 'set -e; unset x; readonly y=1; echo a' 'a'
check 'set -u; echo $x; echo no' 'status 1'
check 'set -u; echo a$x' 'status 1'
check 'set -u; echo ${x-d} ${x:-d} ${x+d}. ${x=e}' 'd d . e'
check 'set -u; echo ${#x}; echo no' 'status 1'
check 'set -u; echo ${x%a}; echo no' 'status 1'
check 'set -u; echo $1; echo no' 'status 1'
check 'set -u; echo $@ $* a "$@"' 'a'
check 'set -u; echo $((x+1)); echo no' 'status 1'
check 'set -u; x=; echo "[$x]"' '[]'
check 'set -u; echo ${y-${x+a}}b' 'b'
check 'set -u; (echo $x); echo $?' '1'
check 'set -u; x=$(echo $z; echo in); echo $?' '1'
check 'set -u; echo $# $? $-' '0 0 u'
check 'set -u; f() { echo $1; }; f; echo no' 'status 1'
check 'set -u; unset IFS; echo a' 'a'
check 'set -u; for i in $x; do true; done; echo no' 'status 1'
check 'set -u; echo a >$x; echo no' 'status 1'
check 'set -u; if [ $x ]; then true; fi; echo no' 'status 1'
check 'set -x; nosuch' 'status 127'
check 'set -v
. ./inc' 'status 1'
check 'set -n; echo a' ''
check 'set -n
echo a' ''
check 'set -n
set +n
echo a' ''
check 'echo b; set -n
)' 'b
status 2'
check 'set -n
if' 'status 2'
check 'set -C; echo a >o; echo b >o; echo $?; cat o' '1
a'
check 'set -C; echo a >o; echo b >|o; cat o; echo c >>o; cat o' 'b
b
c'
check 'set -C; echo a >/dev/null; echo $?' '0'
check 'set -C; ln -s none l; echo a >l; echo $?' '1'
check 'set -C; mkdir d; echo a >d; echo $?' '1'
check 'set -C; echo a >o; set +C; echo b >o; cat o' 'b'
check 'set -o noclobber; >o; >o; echo $?' '1'
check 'echo a >|o; echo b 1>|o; cat o' 'b'
check 'set -C; echo a >o; true >o 2>&1 | cat; cat o' 'a'
check 'echo abc >o; echo X 1<>o; cat o' 'X
c'
check 'echo abc >o; exec 3<>o; read x <&3; echo $x; echo d >&3; cat o' 'abc
abc
d'
check 'echo a > | cat' 'status 2'
check 'echo a >| | cat' 'status 2'
check 'echo a> |o' 'status 2'
check 'set -f; case ab in a*) echo m;; esac' 'm'
check 'set -a; x=5; env | grep ^x=' 'x=5'
check 'set -a; x=5; set +a; y=6; env | grep "^[xy]="' 'x=5'
check 'x=1; set -a; x=2; env | grep ^x=' 'x=2'
check 'set -a; read x <<E
q
E
env | grep ^x=' 'x=q'
check 'set -a; : ${x=4}; env | grep ^x=' 'x=4'
check 'set -a; for x in 7; do env | grep ^x=; done' 'x=7'
check 'set -a; echo $((x=3)); env | grep ^x=' '3
x=3'
check 'x=1; set -a; x=5 eval true; env | grep ^x=' 'x=5'
check 'set -a; getopts a x -a; env | grep ^x=' 'x=a'
check 'set -ef; echo $- | grep -c "e.*f\|f.*e"' '1'
check 'set -e a b; echo $1$2; echo $-' 'ab
e'
check 'set -e -- -x b; echo $1$2' '-xb'
check 'set -e; set --; echo $#' '0'
check 'set a b; set -e; echo $#' '2'
check 'set -o nosuch; echo no' 'status 2'
check 'set -efu; set +ef; echo $-' 'u'
check 'set - a b; echo $1$2 $#' 'ab 2'
check 'set a b; set -; echo $#' '2'
check 'set -- -; echo $1' '-'
check 'x=$(set +o); set -f; eval "$x"; echo $-' ''
check 'set -o | grep -c "noglob"' '1'
check 'set -f; set -o | grep noglob' 'noglob         	on'
check 'set +o | grep "o noglob"' 'set +o noglob'
check 'set -b; echo $?' '0'
check 'set -o vi; set -o | grep "^vi"' 'vi             	on'
check '(set -f); echo $-' ''
check 'x=$(echo $-); echo "$x"' ''
check 'set -f; (echo $-); echo $- | cat' 'f
f'
check 'set -m; sleep 0.1 & wait $!; echo $?' '0'
check 'set -m; echo a; (echo b) | cat; echo $?' 'a
b
0'
check 'set -m; true; set +m; echo $?' '0'
check 'set -m; sleep 5 & kill %1; wait $!; echo $?' '143'
check 'set -m; sleep 0.1; (sleep 0.1); echo $(echo a)' 'a'

mkdir "$work/files"
check 'cd ../files; >a; >b; set -f; x="*"; echo $x *; set +f; echo $x; case ab in a*) echo m;; esac' '* *
a b
m'

check_trace 'set -x; echo a' '+ echo a'
check_trace 'set -x; x=1; echo $x' '+ x=1
+ echo 1'
check_trace 'set -x; x=1 y=2 true' '+ x=1
+ y=2
+ true'
check_trace 'set -x; f() { true a; }; f b' '+ f b
+ true a'
check 'v=1 :; w=2 times >o; u=3 true; echo $v $w $u' '1 2'
check ': >/none/x; echo no' 'status 1'
# Either side can be first.
check '{ set -x; echo a | cat; } 2>&1 | LC_ALL=C sort' '+ cat
+ echo a
a'
check_trace 'PS4="> "; set -x; echo a' '> echo a'
check_trace 'x=2; PS4="\$x "; set -x; true' '2 true'
check_trace 'set -x; set +x; echo a' '+ set +x'
check_trace 'set -x; true "a b" "" \*' '+ true '\''a b'\'' '\'''\'' '\''*'\'''
check_trace 'set -x; for i in 1 2; do true $i; done' '+ true 1
+ true 2'
check_trace 'set -x; if true; then true a; fi' '+ true
+ true a'
check_trace 'set -x; x=$(echo a)' '+ echo a
+ x=a'
check_trace 'set -x; { echo a; } 2>/dev/null' ''
check_trace 'set -x; echo a >o; cat o' '+ echo a
+ cat o'
check_trace 'set -x; command true a' '+ command true a'
check_trace 'set -x; eval "true a"' '+ eval '\''true a'\''
+ true a'
check_trace 'set -x; (true b)' '+ true b'
check_trace 'set -x; x=1' '+ x=1'
check_trace 'set -x; true 2>/dev/null' '+ true'
check_trace 'set -x; x= true ""' '+ x=
+ true '\'''\'''
check_trace 'set -x; cat <<E
$(echo b)
E' '+ cat
+ echo b'
check_trace 'set -v; echo a' ''
check_trace 'set -v
echo a
echo b' 'echo a
echo b'
check_trace 'set -v
if true
then echo a
fi' 'if true
then echo a
fi'
check_trace 'set -v
cat <<E
x
E' 'cat <<E
x
E'
check_trace 'set -v
eval "echo a"' 'eval "echo a"'
check_trace 'set -v
x=$(echo a)' 'x=$(echo a)'
check_trace 'set -v
echo a # c

set +v
echo b' 'echo a # c

set +v'
check_trace 'set -v
(echo a
echo b)' '(echo a
echo b)'
check_trace 'set -x; set - a; echo $1' '+ set - a'

# A job of its own process group: only with monitor.
check 'set -m; sh -c "ps -o pgid= -p \$\$; echo \$\$" | tr -d " " | uniq | wc -l | tr -d " "' 1
check 'sh -c "ps -o pgid= -p \$\$; echo \$\$" | tr -d " " | uniq | wc -l | tr -d " "' 2
check 'set -m; sh -c "kill -STOP \$\$"; [ $? -gt 128 ] && jobs >o; grep -c Stopped o; kill -9 %1' 1
check 'set -m; sleep 9 & kill %1; wait $!; echo $?' 143

printf 'options: %s cases passed\n' "$count"
