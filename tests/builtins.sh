#!/bin/sh
set -eu
shell=$1
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
mkdir -p "$work/missing"
out=$("$shell" -c 'echo -n X; echo " Y"; type echo')
test "$out" = 'X Y
echo is a shell builtin'
out=$("$shell" -c "echo ready; exit 17; echo unreachable") && exit 1
test "$?" -eq 17
test "$out" = ready
status=0
out=$("$shell" -c 'echo before; exit 1 2; echo unreachable' 2>"$work/missing/exit-error") || status=$?
test "$status" -ne 0
test "$out" = before
test -s "$work/missing/exit-error"
status=0
out=$("$shell" -c 'sleep 0 & wait $!; printf "status=%s\\n" "$?"') || status=$?
test "$status" -eq 0
test "$out" = 'status=0'
status=0
out=$("$shell" -c 'wait 99999999') || status=$?
test "$status" -eq 127
status=0
out=$("$shell" -c 'sleep 30 & pid=$!; kill "$pid"; wait "$pid"') || status=$?
test "$status" -eq 143
status=0
out=$("$shell" -c 'sleep 0 & pid=$!; wait "$pid"; wait "$pid"') || status=$?
test "$status" -eq 127
status=0
out=$("$shell" -c 'sleep 0 & wait; printf "status=%s\\n" "$?"') || status=$?
test "$status" -eq 0
test "$out" = 'status=0'
test "$("$shell" -c 'type wait')" = 'wait is a shell builtin'
out=$("$shell" -c 'X=internal; export X; /bin/sh -c '\''printf "%s" "$X"'\''; unset X; printf "[%s]" "${X}"')
test "$out" = 'internal[]'
test "$("$shell" -c 'cd /; /bin/pwd')" = /
test "$("$shell" -c 'ZZ42_TEST=present; set' | grep '^ZZ42_TEST=')" = "ZZ42_TEST='present'"
test "$("$shell" -c 'HOME=/; HOME=/tmp cd; printf "%s:%s" "${HOME}" "${PWD}"')" = /:/private/tmp ||
    test "$("$shell" -c 'HOME=/; HOME=/tmp cd; printf "%s:%s" "${HOME}" "${PWD}"')" = /:/tmp
mkdir -p "$work/physical/deep" "$work/named"
ln -s "$work/physical/deep" "$work/link"
test "$("$shell" -c "cd -L '$work/link/..'; printf '%s' \"\${PWD}\"")" = "$work"
test "$("$shell" -c "cd -P '$work/link/..'; printf '%s' \"\${PWD}\"")" = "$(cd "$work/physical" && pwd -P)"
test "$("$shell" -c "CDPATH='$work' cd named")" = "$work/named"
test "$("$shell" -c "echo first >'$work/out'; echo second")" = second
test "$(cat "$work/out")" = first
test "$("$shell" -c 'echo first >&- || echo recovered')" = recovered
test "$("$shell" -c 'export Z_42_UNSET_FIXTURE; export -p' | grep '^export Z_42_UNSET_FIXTURE')" = 'export Z_42_UNSET_FIXTURE'
"$shell" -c "export Z_42_UNSET_FIXTURE; /usr/bin/env" >"$work/env"
if grep '^Z_42_UNSET_FIXTURE=' "$work/env"; then
    exit 1
fi
status=0
"$shell" -c "exit 7 >'$work/no-such/out'; echo BAD" >"$work/exit" 2>"$work/error" || status=$?
test "$status" = 1
test ! -s "$work/exit"
