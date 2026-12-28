#!/bin/sh
set -eu
shell=$1
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
test "$("$shell" -c 'X=parent; (X=sub; echo "$X" "${X}"); { X=group; echo "${X}"; }; echo "${X}"')" = 'sub sub
group
group'
test "$("$shell" -c '({ echo hi; } | tr a-z A-Z); echo done')" = 'HI
done'
test "$("$shell" -c "{ echo hidden >&10 || echo rejected; echo nested 10>'$work/fd' >&10; } >'$work/out'; echo done")" = done
test "$(cat "$work/fd")" = nested
test "$(cat "$work/out")" = rejected
test "$("$shell" -c 'X=original; (cd /; X=changed; exit 3) || echo status=${?}; echo "${X}"')" = 'status=3
original'
