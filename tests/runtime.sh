#!/bin/sh
set -eu
shell=$1
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
compare() {
    theirs=0 ours=0
    LC_ALL=C bash --posix -c "$1" >"$work/bash" 2>"$work/bash.err" || theirs=$?
    LC_ALL=C "$shell" -c "$1" >"$work/ours" 2>"$work/ours.err" || ours=$?
    cmp "$work/bash" "$work/ours"
    test "$theirs" -eq "$ours"
}
compare 'printf "%s\n" one "two words"; false && printf skipped || printf recovered'
compare 'X=internal; printf "%s\n" "${X}"; X=temporary /bin/sh -c '\''printf "%s\n" "$X"'\''; printf "%s\n" "$X"'
compare 'false; printf "%s\n" "$?"'
compare 'missing_command_for_42sh_tests'
test "$("$shell" -c 'false; printf "%s\n" "${?}"')" = 1
test "$(printf 'printf "%s\\n" line\n' '%s' | "$shell")" = line
