#!/bin/sh
set -eu
case $1 in
    /*) shell=$1 ;;
    *) shell=$PWD/$1 ;;
esac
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
touch -t 202001010000 "$work/older"
touch -t 202101010000 "$work/newer"
touch -t 202001010000 "$work/same"
ln "$work/older" "$work/hard"
ln -s older "$work/soft"
answer() {
    status=0
    (cd "$work" && LC_ALL=C "$shell" -c "$2") >/dev/null 2>&1 || status=$?
    if [ "$status" -ne "$1" ]; then
        printf 'Unexpected status %s, expected %s for %s\n' "$status" "$1" "$2" >&2
        exit 1
    fi
}
answer 0 'test a "<" b'
answer 1 'test b "<" a'
answer 1 'test a "<" a'
answer 0 'test b ">" a'
answer 1 'test a ">" b'
answer 1 'test a ">" a'
answer 0 'test "" "<" a'
answer 0 'test 10 "<" 9'
answer 0 'test Z "<" a'
answer 1 'test ! a "<" b'
answer 0 'test newer -nt older'
answer 1 'test older -nt newer'
answer 1 'test older -nt same'
answer 0 'test older -nt missing'
answer 1 'test missing -nt older'
answer 1 'test missing -nt missing'
answer 0 'test older -ot newer'
answer 1 'test newer -ot older'
answer 1 'test older -ot same'
answer 0 'test missing -ot older'
answer 1 'test older -ot missing'
answer 1 'test missing -ot missing'
answer 0 'test older -ef hard'
answer 0 'test older -ef soft'
answer 1 'test older -ef same'
answer 1 'test older -ef missing'
answer 1 'test missing -ef missing'
answer 0 'test ! older -ef same'
answer 1 'test ! -nt !'
answer 0 'test -nt'
answer 2 'test -nt older'
python3 -c '
import os, sys
os.utime(sys.argv[1] + "/older", ns=(10**18 + 1000, 10**18 + 1000))
os.utime(sys.argv[1] + "/same", ns=(10**18, 10**18))' "$work"
answer 0 'test older -nt same'
answer 0 'test same -ot older'
answer 1 'test same -nt older'
