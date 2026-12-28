#!/bin/sh
set -eu
shell=$1
out=$("$shell" -c 'echo -n X; echo " Y"; type echo')
test "$out" = 'X Y
echo is a shell builtin'
out=$("$shell" -c "echo ready; exit 17; echo unreachable") && exit 1
test "$?" -eq 17
test "$out" = ready
out=$("$shell" -c 'X=internal; export X; /bin/sh -c '\''printf "%s" "$X"'\''; unset X; printf "[%s]" "${X}"')
test "$out" = 'internal[]'
test "$("$shell" -c 'cd /; /bin/pwd')" = /
test "$("$shell" -c 'ZZ42_TEST=present; set' | grep '^ZZ42_TEST=')" = "ZZ42_TEST='present'"
test "$("$shell" -c 'HOME=/; HOME=/tmp cd; printf "%s:%s" "${HOME}" "${PWD}"')" = /:/private/tmp ||
    test "$("$shell" -c 'HOME=/; HOME=/tmp cd; printf "%s:%s" "${HOME}" "${PWD}"')" = /:/tmp
