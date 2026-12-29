#!/bin/sh
# Compound commands, functions and positional parameters. The expected results
# are those of bash --posix, unless a comment says otherwise.
set -eu
case $1 in
    /*) shell=$1 ;;
    *) shell=$PWD/$1 ;;
esac
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
cd "$work"

# check NAME EXPECTED [ARGUMENT ...], with the script on standard input. It is run
# as a file.
check()
{
    name=$1
    printf '%s\n' "$2" >expected
    shift 2
    cat >script
    "$shell" script "$@" >out 2>err </dev/null || echo "status $?" >>out
    if ! cmp -s expected out; then
        echo "scripting.sh: $name" >&2
        diff expected out >&2 || true
        cat err >&2
        exit 1
    fi
}

check 'if' 'a
c 0
b
none 0
last 1
sub
group
no
file' <<'E1'
if true; then echo a; else echo b; fi
if false; then echo a; elif true; then echo c $?; elif true; then echo d; else echo b; fi
if false; then echo a; elif false; then echo c; else echo b; fi
if false; then echo a; elif false; then echo b; fi; echo none $?
if true; then false; fi; echo last $?
if (true) then (echo sub) fi
if { true; } then { echo group; } fi
if false
then
    echo yes

else
    echo no # fi
fi
if true; then cat; fi >copy <<E
file
E
cat copy
E1

check 'while and until' '0
1
status 0
2
1
none 0
once
pipe
read 2
4
2
end 1' <<'E2'
i=0; while test $i -lt 2; do echo $i; i=$((i+1)); done; echo status $?
until test $i -eq 0; do echo $i; i=$((i-1)); done
while false; do echo no; done; echo none $?
until false; do echo once; break; done
while true; do echo pipe; break; done | cat
while ! test -f made; do echo 2 >made; done; echo read $(cat made)
x=5; while test $x -gt 0; do
    x=$((x-1)); case $x in 3) continue;; 1) break;; esac; echo $x
done; echo end $x
E2

check 'for' '[a b]
[c1]
[c2]
[a]
[b]
[a b]
<1>
<2 3>
<>
<1>
<2 3>
<>
none 0
a 1
2
2
here a
here b
fails 1' 1 '2 3' '' <<'E3'
: >c1 2>/dev/null || true; echo >c1; echo >c2
for x in "a b" c?; do echo "[$x]"; done
v='a b'; for x in $v "$v"; do echo "[$x]"; done
for x; do echo "<$x>"; done
for x
do echo "<$x>"; done
for x in; do echo no; done; echo none $?
x=1; for x in "a $x"; do echo $x; done
x=2; for y in $x $x; do x=3; echo $y; done
for x in a b; do cat <<E
here $x
E
done
for x in 1 2; do false; done; echo fails $?
E3

check 'break and continue' '1x
3x
end
1x
1y
out 0
1
3
99 1
1
2
inner 1
inner 2
last 0' <<'E4'
for a in 1 2 3; do for b in x y; do
    if test $b = y; then continue 2; fi; test $a = 2 || echo $a$b
done; echo never; done; echo end
for a in 1 2; do for b in x y; do test $a = 2 && break 2; echo $a$b; done; done; echo out $?
for a in 1 2 3; do test $a = 2 && continue; echo $a; done
for a in 1 2; do break 99; done; echo 99 $a
for a in 1 2; do echo $a; continue 99; done
for a in 1 2; do while true; do echo inner $a; break; done; done
break 2>/dev/null; echo last $?
E4

check 'case' 'glob
alternative
none 0
empty 0
quoted
set
expanded
literal
nothing
esac
slash
first
nested
done' <<'E5'
case abc in b*) echo no;; a*) echo glob;; *) echo other;; esac
case abc in (x | abc) echo alternative ;; esac
case x in y) echo n;; esac; echo none $?
false; case x in x) ;; esac; echo empty $?
case abc in "a*") echo no;; a\*) echo no;; *) echo quoted;; esac
case abc in [!z]bc) echo set;; esac
p='a*'; case abc in $p) echo expanded;; esac
case abc in "$p") echo no;; *) echo literal
esac
case "" in ?) echo no;; "") echo nothing;; esac
case esac in (esac) echo esac;; esac
case /a/b in */b) echo slash;; esac
case a in a) echo first;; $(echo no >&2)a) echo second;; esac
case a in
    a)
        case b in
            b) echo nested ;;
        esac
        ;;
esac
case in in in) echo done;; esac
E5

# Bash 3.2 cannot parse some of these, later ones can.
check 'case in substitutions' 'one two
q)
sh )
one
o)
back
process' <<'E6'
echo $(case x in x) echo one;; esac) $(case y in (y) echo two;; esac)
echo "$(case x in a|x) echo "q)";; esac)"
echo $(case x in x) (echo sh);; esac; echo ")")
for y in "$(for i in 1 2; do case $i in 1) echo one;; *) echo "o)";; esac; done)"; do echo "$y"; done
echo `case x in x) echo back;; esac`
cat <(case x in x) echo process;; esac)
E6

check 'functions' 'f 0 script
f 2 script a b c
status 5
status 1
1
status 7
in
tmp
out
sub
status 3
body
piped
here 1
here 2
4
3
2
1
120
g1
old
new
still
gone 127
mine
real
function' <<'E7'
f() { echo f $# script $*; }; f; f a 'b c'
f() { return 5; echo no; }; f; echo status $?
f() { false; return; }; f; echo status $?
f() { for i in 1 2 3; do while true; do test $i = 2 && return 7; echo $i; break; done; done; }
f; echo status $?
f() { x=in; }; x=out; f; echo $x
f() { echo $x; }; x=out; x=tmp f; echo $x
f() (x=no; echo sub; exit 3); f; echo status $?
f() { echo body; } >file; f; cat file
f() { cat; }; echo piped | f
f() { cat <<E
here $1
E
}; f 1; f 2
f()
if test $1 -gt 0; then echo $1; f $(($1-1)); fi
f 4
f() { if test $1 -le 1; then echo 1; else echo $(($1 * $(f $(($1-1))))); fi; }; f 5
f() { g() { echo g1; }; }; f; g
f() { f() { echo new; }; echo old; }; f; f
f() { unset -f f; echo still; }; f; f 2>/dev/null; echo gone $?
echo() { printf 'mine\n'; }; echo; unset -f echo; echo real
f() { true; }; if type f | grep function >/dev/null; then echo function; fi
E7

check 'redirections and jobs of functions' 'err
out
f
f
f
f
exit
status 4' <<'E8'
f() { echo err >&2; echo out; }; f >both 2>&1; cat both
f() { echo f; }; f | cat; echo $(f); (f); f & wait
f() { echo exit; exit 4; }; f; echo no
E8

# As in POSIX, a loop around the call is not that of the function.
check 'break in a function' '1
2' <<'E9'
f() { break; }; for i in 1 2; do f 2>/dev/null; echo $i; done
E9

check 'parameters' '3 a <b  c> <>
<a><b  c><>
<a><b><c>
<a b  c >
<xa><b  c><y>
b c
2
rest 0 <>
1:0 11
11 11
def def none
v alt v
foo c
12
a  b
<a><><b>
<a><b>
end
1
0' a 'b  c' '' <<'E10'
echo $# $1 "<$2>" "<$3>"
printf '<%s>' "$@"; echo
printf '<%s>' $@; echo
printf '<%s>' "$*"; echo
printf '<%s>' "x$@y"; echo
f() { echo $2; }; f "$@"
shift; echo $#
shift 2; echo rest $# "<$1>"
set -- 1 2 3 4 5 6 7 8 9 0 11; echo $1:${10} ${11}
echo $11 ${#}
set --; echo ${1:-def} "${1-def}" "${@:-none}"
set -- v; echo ${1:-def} ${1:+alt} "${@:-none}"
set -- foo.c; echo ${1%.c} ${1##*.}
set -- 3 4; echo $(($1 * $2))
set -- 'a  b'; x=$1; echo "$x"
set -- a '' b; printf '<%s>' "$@"; echo; printf '<%s>' $@; echo
set --; for x in "$@" $@ $*; do echo no; done; echo end
for x in "$*"; do echo $((1)); done
shift 2>/dev/null || echo $#
E10

check 'parameters and IFS' 'a:b a b
a:b
ab
<a><b><c>
<a:b><c>' a b <<'E11'
IFS=:; echo "$*" "$@"; x=$*; echo "$x"
IFS=; echo "$*"
IFS=:; set -- a:b c; printf '<%s>' $@; echo; printf '<%s>' "$@"; echo
E11

check 'shell parameters' 'script
script
same' <<'E12'
echo $0; f() { echo $0; }; f x
echo $$ >a; (echo $$) >b; cmp a b && echo same
E12

check 'negation' '1
0
0
0
neg
or
and
in for' <<'E13'
! true; echo $?; ! false; echo $?; ! true | false; echo $?; ! (exit 3); echo $?
if ! false; then echo neg; fi
! true || echo or
! false && echo and
for x in !; do test $x = ! && echo in for; done
E13

check 'words that are not reserved' 'if then else fi do done case esac for while until in ! { }
127
127
x' <<'E14'
echo if then else fi do done case esac for while until in ! { }
"if" 2>/dev/null; echo $?
\while 2>/dev/null; echo $?
fi=x; echo $fi
E14

check 'in lists and pipelines' 'x
2
1
bg
inner
none 127' <<'E15'
false || if true; then echo x; fi && while false; do echo; done
{ for i in 1 2; do echo $i; done; } | sort -r
if true; then echo bg; fi & wait
x=$(f() { echo inner; }; f); echo $x; f 2>/dev/null; echo none $?
E15

# Aliases know where commands begin, and leave reserved words alone.
check 'aliases' 'if
then
body
item
pattern
word say' <<'E16'
alias say=echo if='echo no' in=no
if say if; then say then; fi
for in in body; do say $in; done
case say in say) say item;; esac
case x in y) ;; x) say pattern;; esac
say word say
E16

# The status of a file that cannot run, and the arguments behind a command.
expect()
{
    if test "$2" != "$3"; then
        echo "scripting.sh: $1: $3" >&2
        exit 1
    fi
}
status() { "$shell" "$@" >out 2>&1 </dev/null && echo 0 || echo $?; }
expect 'missing file' 127 "$(status missing)"
expect 'directory' 126 "$(status "$work")"
printf 'echo\0' >binary
expect 'binary' 126 "$(status binary)"
expect 'unknown option' 2 "$(status -Z)"
expect 'syntax error' 2 "$(status -c 'if true; then fi')"
expect 'missing end' 2 "$(status -c 'while true; do echo')"
expect 'return outside' 1 "$(status -c 'return 3')"
expect 'command name' 'n a b 2' "$("$shell" -c 'echo $0 "$@" $#' n a b)"
expect 'recursion' 1 "$(status -c 'f() { f; }; f')"
expect 'recursion with everything' 1 \
    "$(status -c 'f() { if true; then for i in 1; do case a in a) { f | cat; f; } >/dev/null;; esac; done; fi; }; g() { { g; }; }; g')"
"$shell" -c 'i=0; while test $i -lt 20000; do i=$((i+1)); done; echo $i' >out
expect 'long loop' 20000 "$(cat out)"
returns_at_once() {
    started=$(date +%s)
    "$shell" -c "x=\$($1)" </dev/null
    [ $(($(date +%s) - started)) -lt 4 ] && echo yes || echo no
}
for list in '(sleep 5; true) >/dev/null 2>&1 &' '{ sleep 5; true; } >/dev/null 2>&1 &' \
    '{ (sleep 5; true) & } >/dev/null 2>&1' 'f() { sleep 5; true; }; f >/dev/null &' \
    '(sleep 5; true) >/dev/null | cat >/dev/null &'; do
    expect "no wait for $list" yes "$(returns_at_once "$list")"
done

echo "scripting: all cases passed"
