#!/bin/sh
# Aliases take effect from the next line, so the scripts are read from standard
# input. The expected results are those of bash --posix.
set -eu
case $1 in
    /*) shell=$1 ;;
    *) shell=$PWD/$1 ;;
esac
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
cd "$work"

# check NAME EXPECTED, with the script on standard input
check()
{
    "$shell" >out 2>err || true
    printf '%s\n' "$2" >expected
    if ! cmp -s expected out; then
        echo "alias.sh: $1" >&2
        cat out err >&2
        exit 1
    fi
}

check 'position and quoting' 'hi there
a
a
after hi
in
two
var=1
a a' <<'E1'
alias a='echo hi'
a there
echo a
echo 'a'
\a 2>/dev/null
"a" 2>/dev/null
alias a='echo after'
a hi
alias a=echo
X=1 a in
>/dev/null a out
2>/dev/null a two
alias set='V=1'
set
a var=$V
a a a
alias a=';echo wrong'
>/dev/null 2>&1 } a
E1
check 'the same line' 'old
new' <<'E1'
alias a='echo old'
alias a='echo new'; a
a
E1
check 'lists, groups and substitutions' 'p
p
p
p
p
p p
p
p
last' <<'E1'
alias p='echo p'
true && p
false || p
(p)
{ p; }
p | cat
echo $(p) `p`
cat <(p)
alias e='p;echo last'
e | tail -n 1
E1
check 'values with syntax' 'y
one
two
open  more
2
body 2
to' <<'E1'
alias a='echo x | tr x y'
a
alias a='echo one;'
a echo two
alias a="echo 'open "
a more'
alias a='echo 2'
a>file
cat file
alias a='cat <<E'
a
body $((1+1))
E
alias a='echo to >'
a file
cat file
E1
check 'a blank at the end' 'world
echo world
word last
C' <<'E1'
alias e='echo ' w=world
e w
e e w
alias w='word ' z=last
e w z
alias a='b ' b='echo ' c=C
a c
E1
check 'recursion' 'deep
echo
status 127' <<'E1'
alias a=b b=c c='echo deep'
a
alias echo='echo echo'
echo
unalias echo
alias a=b b=a
b 2>/dev/null
echo status $?
E1
# A list in parentheses is read as a whole before any of it runs.
check 'subshells' '1
1' <<'E1'
alias a='echo 1'
(alias a='echo 2')
(alias a='echo 2'
a)
a
E1
check 'the builtins' "a='1'
0
b='it'\\''s'
1
a='1'
b='it'\\''s'
1
1
2
2
1
gone
a is aliased to \`1'
unalias is a shell builtin
0" <<'E1'
alias b="it's" a=1
alias a
echo $?
alias nope b 2>/dev/null
echo $?
alias
unalias nope 2>/dev/null
echo $?
alias 'x y=1' 2>/dev/null
echo $?
alias -x 2>/dev/null
echo $?
unalias 2>/dev/null
echo $?
unalias b nope 2>/dev/null
echo $?
alias b 2>/dev/null || echo gone
type a unalias
unalias -a
alias
echo $?
E1

# What is listed can be read in again.
"$shell" >out <<'E1'
alias a='it'\''s "x" $y' b=
alias -- -c='1
2'
alias
E1
{
    sed "/^[^ ']*='/s/^/alias -- /" out
    echo alias
} | "$shell" >again
cmp out again
test "$(grep -c "='" out)" = 3

# Text that doubles again and again ends with a diagnostic, and a long chain, too.
{
    names='a b c d e f g h i j k l m n o p q r s t u v w x y z'
    last=
    for name in $names; do
        test -z "$last" || echo "alias $last='$name $name '"
        last=$name
    done
    echo a
    echo 'echo status $?'
} | "$shell" >out 2>err
test "$(cat out)" = 'status 1'
grep -q 'alias expansion is too long' err

# The options that do not exist. An operand behind them is left alone.
check 'invalid options' '2
2
2
2
0
1
kept' <<'E_OPT'
alias a='echo kept'
unalias -x 2>/dev/null; echo $?
unalias -x a 2>/dev/null; echo $?
unalias 2>/dev/null; echo $?
alias -x 2>/dev/null; echo $?
unalias -- 2>/dev/null || alias -- >/dev/null; echo $?
unalias - 2>/dev/null; echo $?
a
E_OPT
