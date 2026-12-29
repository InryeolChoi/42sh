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

compare_bash() {
    command=$1
    printf '%s' "$command" > "$tmp/command"
    bash --posix -c "$command" > "$tmp/bash.out"
    "$shell" -c "$command" > "$tmp/shell.out"
    cmp "$tmp/bash.out" "$tmp/shell.out"
}

tab=$(printf '\t')
compare_bash "cat <<-E
${tab}${tab}stripped
  spaces stay
${tab}E"

# Tabs introduced by expansion are not stripped.
compare_bash "value=\"\$(printf '\\tvalue')\"
cat <<-E
\$value
E"

# Quoted delimiters still select tab stripping, but suppress expansion.
compare_bash "cat <<-'E'
\$value
E"

# An explicit descriptor and mixed here-document operators are supported.
compare_bash "cat 3<<-E 0<&3
${tab}descriptor
E
cat <<B
${tab}ordinary
B"

# Backslash-newline continues an unquoted body after tabs are stripped.
compare_bash "cat <<-E
${tab}one\\
${tab}two
E"

# With a space, the hyphen is part of the delimiter word.
compare_bash "cat << -E
ordinary
-E"

# The delimiter may be the final line without a newline.
compare_bash "cat <<-E
${tab}no final newline
E"
