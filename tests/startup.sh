#!/bin/sh
# Options and arguments of the shell itself, the variables it begins with, and
# patterns of file names. The expected results are those of bash --posix or dash.
set -eu
case $1 in
    /*) shell=$1 ;;
    *) shell=$PWD/$1 ;;
esac
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
cd "$work"
count=0

# expect INPUT WANT ARGUMENT...: run the shell and compare its output, with "status N"
# behind it unless that is 0.
expect() {
    input=$1
    want=$2
    shift 2
    printf '%s\n' "$input" | env -u ENV -u PS1 HISTFILE= "$shell" "$@" >out 2>err \
        || echo "status $?" >>out
    compare "$want" "$*"
}

compare() {
    if [ "$(cat out)" != "$1" ]; then
        printf 'startup: %s\nwant: %s\ngot:  %s\n' "$2" "$1" "$(cat out)" >&2
        cat err >&2
        exit 1
    fi
    count=$((count + 1))
}

printf 'echo "f $1 $2"\nfalse\necho "after $#"\n' >f

expect '' 'status 1' -ec 'false; echo no'
expect '' 'status 1' -e -c 'false; echo no'
expect '' 'status 1' -c -e 'false; echo no'
expect '' 'status 1' -uc 'echo $x; echo no'
expect '' 'a *' -o noglob -c 'echo a *'
expect '' 'k *' -eu -o noglob -c 'echo $1 *' n k
expect '' 'status 2' -c
expect '' 'status 2' -Z -c 'echo no'
expect '' 'status 2' -o nosuch -c 'echo no'
expect '' 'a' -c -- 'echo a'
expect '' 'x=1' -ac 'x=1; env | grep ^x='
expect '' '' -nc 'echo no'
expect '' '1' -Cc '>o; >o; echo $?'
expect '' '' -c ''
expect '' 'name' -c 'echo $0' name
expect 'echo "$1 $2 $#"' 'q r 2' -s q r
expect 'echo "$#"' '0'
expect 'echo $1; false; echo no' 'q
status 1' -es q
expect 'echo $1' '-q' -s -- -q
expect 'echo $1' 'f' -s f
expect 'read x
hello
echo $x' 'hello' -s
space=' '
expect '' 'f x'"$space"'
status 1' -e f x
expect '' 'f y'"$space"'
after 1' -- f y
expect '' 'f -e -c
after 2' f -e -c
expect '' 'f a'"$space"'
after 1' - f a
expect 'mkdir unclosed; cd unclosed; >"[x"; >"x["; >"[]"; echo [*; echo *[; echo *[]; echo [[:alpha:]*; echo [a*' '[] [x
x[
[]
[[:alpha:]*
[a*' -s
expect 'case "[x" in [*) echo match;; esac; case "a[" in *[) echo match;; esac; v="[ab"; echo ${v#[}' 'match
match
ab' -s
expect '' '' -n f
expect '' 'status 127' -- ./none

# An interactive shell without a terminal: errors do not end it.
expect 'echo a
false
echo $?
)
echo b' 'a
1
b' -i
expect '' '1' -ic 'false; echo $?'
expect '' 'status 1' -ic 'echo ${x?}; echo no'
expect '' 'i' -ic 'case $- in *i*) echo i;; esac'

# prompts ENVIRONMENT INPUT WANT: what it writes to the standard error.
prompts() {
    printf '%s\n' "$2" | env -u ENV -u PS1 HISTFILE= "$1" "$shell" -i >err 2>out || :
    compare "$3" "$1 $2"
}
prompts PS1=A 'if true
then cat <<E
x
E
fi' 'A> > > > A'
prompts 'PS1=$(false)"$?" ' '(exit 3)
echo a' '"0" "3" "0" '
prompts 'PS1=!!! ' 'echo a' '!1 !2 '
prompts 'PS1=${x?}' 'x=y' '42sh: x: parameter not set
${x?}y'

# ENV is for interactive shells only, and its value is expanded.
echo 'echo from ENV; return; echo no' >env
count_env() {
    env ENV='$PWD/env' HISTFILE= PWD="$work" "$shell" "$@" -c 'echo a' >out 2>err </dev/null
}
count_env -i
compare 'from ENV
a' 'ENV with -i'
count_env
compare a 'ENV without -i'

env IFS=x "$shell" -c 'v=axb; echo $v' >out
compare axb 'IFS from the environment'
env -i "$shell" -c 'ls / >/dev/null && echo found; env | grep ^PATH=; echo "$PS4"; set -x; true' >out 2>err
compare 'found
+ ' 'an empty environment'
env -u PS4 "$shell" -c "x=3; PS4=\"it's \\\$x \"; set -x; true" >err 2>out
compare "it's 3 true" 'PS4 with a quote'

# Patterns
mkdir files files/d files/d/e files/.dot
cd files
: >a >b >Ab >1 >.h >d/a >d/b.c >d/e/z >d/.p >.dot/k >'a*' >'[x'
ln -s none dangling
names() {
    "$shell" -c "printf '<%s>' $1" >../out 2>../err
    cd ..
    compare "$2" "$1"
    cd files
}
names '[[:alpha:]]' '<a><b><d>'
names '[[:digit:]]' '<1>'
names '[[:upper:]]*' '<Ab>'
names '[![:lower:]]' '<1>'
names '[[:upper:][:digit:]]*' '<1><Ab>'
names '[[:alpha:]' '<[[:alpha:]>'
names '"[[:alpha:]]"' '<[[:alpha:]]>'
names '[[":alpha:"]]' '<[[:alpha:]]>'
names '.*' '<.dot><.h>'
names '*' '<1><Ab><[x><a><a*><b><d><dangling>'
names '*/' '<d/>'
names '*/*' '<d/a><d/b.c><d/e>'
names '*/*/' '<d/e/>'
names 'd//?' '<d//a><d//e>'
names './d/[ab]*' '<./d/a><./d/b.c>'
names '../files/d/.[!.]*' '<../files/d/.p>'
names 'a\*' '<a*>'
names 'a[*]' '<a*>'
names '[[]x' '<[x>'
names '[x' '<[x>'
names 'none*' '<none*>'
names '*/none' '<*/none>'
names 'd*g' '<dangling>'

"$shell" -c 'case a in [[":alpha:"]]) echo no;; [[:alpha:]]) echo yes;; esac' >../out
cd ..
compare yes 'a quoted class name'

printf 'startup: %s cases passed\n' "$count"
