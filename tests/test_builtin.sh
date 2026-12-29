#!/bin/sh
set -eu
shell=$1
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
printf x >"$work/file"
ln -s missing "$work/link"
mkfifo "$work/pipe"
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
# -n tests for a non-empty string, -h for a symbolic link, -t for a terminal descriptor.
compare "test -n ''"
compare 'test -n x'
compare 'test -n'
compare "test -h '$work/link'"
compare "test -h '$work/file'"
compare "test -h '$work/missing'"
nonzero 'test -t x'
nonzero 'test -t 1.5'
compare 'test -t 0'
compare 'test -t 99'
compare 'test -t -1'
compare 'test -t'
nonzero 'test -t 99999999999999999999999'
test "$("$shell" -c 'test -n x && echo yes')" = yes
test "$("$shell" -c 'test -n "" || echo no')" = no
test "$("$shell" -c "test -h '$work/link' && echo yes")" = yes
