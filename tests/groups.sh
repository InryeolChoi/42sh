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
test "$("$shell" -c 'X=outside; x=$(X=inside; printf "%s\n\n" "${X}"); echo "${x}:${X}"')" = inside:outside
test "$("$shell" -c 'echo "$(echo "$(echo nested)")"')" = nested
test "$("$shell" -c 'printf "[%s]" "`printf legacy`"')" = '[legacy]'
test "$("$shell" -c 'A=$(false); echo "${?}"')" = 1
test "$("$shell" -c 'cat <<E
$(printf heredoc)
E
')" = heredoc
test "$("$shell" -c 'echo "$(printf abc)suffix"')" = abcsuffix
test "$("$shell" -c 'false; X=$(); echo "${?}"')" = 0
test "$("$shell" -c 'false; X=$(# comment
); echo "${?}"')" = 0
test "$("$shell" -c 'false; X=$(echo "${?}"); echo "${X}"')" = 1

# A group may end just after another one, but nowhere else without a separator.
test "$("$shell" -c '{ { echo a; } }; { (echo b) }; { { echo c; } && (echo d) }')" = 'a
b
c
d'
for text in '{ echo a; } }' '{ { echo a; } >/dev/null }' '{ echo a }'; do
    status=0
    "$shell" -c "$text" >/dev/null 2>&1 || status=$?
    test "$status" -eq 2
done
