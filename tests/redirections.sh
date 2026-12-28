#!/bin/sh
set -eu
shell=$1
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
"$shell" -c "printf first > '$tmp/out'; printf second >> '$tmp/out'"
test "$(cat "$tmp/out")" = firstsecond
test "$("$shell" -c "cat < '$tmp/out' | tr a-z A-Z")" = FIRSTSECOND
test "$("$shell" -c "/bin/sh -c 'printf out; printf err >&2' 2>&1 > '$tmp/out'")" = err
test "$(cat "$tmp/out")" = out
test "$("$shell" -c "/bin/sh -c 'printf out; printf err >&2' > '$tmp/out' 2>&1")" = ''
test "$(cat "$tmp/out")" = outerr
test "$("$shell" -c 'X=expanded; cat <<E
$X can contain "quotes"
E
cat <<'"'"'E'"'"'
$X
E
')" = 'expanded can contain "quotes"
$X'
test "$("$shell" -c 'cat <<DOC |
payload
DOC
tr a-z A-Z
')" = PAYLOAD
test "$("$shell" -c 'cat <<DOC &&
word
DOC
printf yes
')" = 'word
yes'
test "$("$shell" -c 'cat <<EOF
joined
E\
OF
')" = joined
