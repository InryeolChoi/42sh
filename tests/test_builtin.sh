#!/bin/sh
set -eu
shell=$1
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
printf x >"$work/file"
ln -s missing "$work/link"
mkfifo "$work/pipe"
compare() {
    theirs=0 ours=0
    bash --posix -c "$1" >/dev/null 2>&1 || theirs=$?
    "$shell" -c "$1" >/dev/null 2>&1 || ours=$?
    if [ "$ours" -ne "$theirs" ]; then
        printf 'Unexpected status %s, expected %s for %s\n' "$ours" "$theirs" "$1" >&2
        exit 1
    fi
}
compare 'test'
compare "test ''"
compare 'test !'
compare 'test ! x'
compare "test ! ''"
compare 'test ! = !'
compare 'test 9 -ge 6'
compare 'test 9 -lt 6'
compare 'test -2 -le -2'
compare 'test -2 -eq -2'
compare 'test 5 -ne 6'
compare 'test x -eq 1'
compare "test -z ''"
compare "test -e '$work/link'"
compare "test -L '$work/link'"
compare "test -d '$work'"
compare "test -f '$work/file'"
compare "test -s '$work/file'"
compare "test -p '$work/pipe'"
compare "test -c /dev/null"
compare 'test -b /dev/null'
test "$("$shell" -c 'test a = a && echo yes')" = yes
