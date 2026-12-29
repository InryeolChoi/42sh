#!/bin/sh
# Arithmetic expansion, compared with Bash.
set -eu
shell=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
results=$(cd "${2:-.}" && pwd)/arithmetic-results
mkdir -p "$results"
cd "$results"
fail() {
    printf 'arithmetic: %s: %s\n' "$1" "$2" >&2
    exit 1
}
# Same output and status as Bash.
compare() {
    theirs=0 ours=0
    LC_ALL=C bash --posix -c "$1" >"$results/bash" 2>"$results/bash.err" || theirs=$?
    LC_ALL=C "$shell" -c "$1" >"$results/ours" 2>"$results/ours.err" || ours=$?
    cmp "$results/bash" "$results/ours" || fail output "$1"
    test "$theirs" -eq "$ours" || fail "status $ours, not $theirs" "$1"
}
# Same output as Bash, both fail, and we say why once.
compare_error() {
    theirs=0 ours=0
    LC_ALL=C bash --posix -c "$1" >"$results/bash" 2>"$results/bash.err" || theirs=$?
    LC_ALL=C "$shell" -c "$1" >"$results/ours" 2>"$results/ours.err" || ours=$?
    cmp "$results/bash" "$results/ours" || fail output "$1"
    test "$theirs" -ne 0 && test "$ours" -eq 1 || fail "status $ours" "$1"
    test "$(wc -l <"$results/ours.err")" -eq 1 || fail diagnostics "$1"
}

# Values
compare 'printf "<%s>" $((1+2)) $(( 3 * 4 )) $((10/3)) $((10%3))'
compare 'printf "<%s>" $((-5)) $((+5)) $((-(2+3))) $((1 - -1))'
compare 'printf "<%s>" $((010)) $((0x10)) $((0X10)) $((0x1f))'
compare 'printf "<%s>" $((2*3+4)) $((10-3-2)) $((100/10/2)) $((12+14/3*2-7%4))'
compare 'printf "<%s>" $((2--1)) $((-1-1)) $((2 - -1))'

# Comparisons and logic
compare 'printf "<%s>" $((2<3)) $((2<=3)) $((2>3)) $((2>=3)) $((2==2)) $((2!=2))'
compare 'printf "<%s>" $((1&&1)) $((1&&0)) $((0||1)) $((0||0)) $((3&&4))'
compare 'printf "<%s>" $((1?2:3)) $((0?2:3))'
# Bash 3.2 divides even in the branch that is not taken.
test "$("$shell" -c 'echo $((0?1/0:2)) $((1?2:1/0))')" = '2 2' \
    || fail output 'division in a branch not taken'
compare 'x=1; printf "<%s>" $((x == 1)) $((x != 1))'

# Variables
compare 'x=3; printf "<%s>" $((x)) $((x+1)) $((x*x))'
compare 'x=; printf "<%s>" $((x)) $((x+1))'
compare 'unset x; printf "<%s>" $((x)) $((x+1))'
compare 'x=1+1; printf "<%s>" $((x))'
compare 'x=5; printf "<%s>" $(( $x + 1 )) $(( ${x} + 1 ))'
compare 'x=1+1; printf "<%s>" $(( $x ))'
compare 'x=0x10; printf "<%s>" $((x))'

# Changes of variables
compare 'x=5; printf "<%s>" $((x++)) $x'
compare 'x=5; printf "<%s>" $((x--)) $x'
compare 'x=5; printf "<%s>" $((++x)) $x'
compare 'x=5; printf "<%s>" $((--x)) $x'
compare 'x=5; y=$((x++)); printf "<%s>" $x $y'
compare 'x=5; printf "<%s>" $((x++ + x++)) $x'

# Where the expansion happens
compare 'printf "<%s>" "$((1+2))"'
compare 'printf "<%s>" ${u:-$((1+1))}'
compare 'x=; printf "<%s>" ${x:-$((1+1))}'
compare 'v=$((1+1)); printf "<%s>" "$v"'
compare 'IFS=:; v=$((1+2)); printf "<%s>" $v'
compare 'printf "<%s>" $(( $(echo 3) + 1 ))'
compare 'printf "<%s>" $(( `echo 4` + 1 ))'
compare 'printf "<%s>" $(( $((2+3)) * 2 ))'
compare 'printf "<%s>" $( (echo hi) )'
compare 'printf "<%s>" \$( (echo hi) )'
compare 'printf "<%s>" "$((1+2))"'
compare "/bin/cat <<E
\$((5+5))
E"
compare 'echo hi >$((1+1)).txt; cat 2.txt'

# Never in single quotes, and never after a backslash
compare "printf '<%s>' \$((1+2))"
compare "printf '<%s>' '\$((1+2))'"
compare "printf '<%s>' \"\\\$((1+2))\""

# Bitwise operators and shifts
compare 'printf "<%s>" $((5 & 3)) $((5 | 3)) $((5 ^ 3)) $((~5)) $((!5)) $((!0))'
compare 'printf "<%s>" $((1 << 4)) $((256 >> 4)) $((-1 >> 1))'
compare 'printf "<%s>" $((1 | 2 & 3)) $((1 ^ 2 | 4)) $((2 + 3 * 4))'

# Assignment
compare 'x=5; printf "<%s>" $((x = 3)) $x'
compare 'x=5; printf "<%s>" $((x += 2)) $x'
compare 'x=5; printf "<%s>" $((x -= 2)) $x'
compare 'x=5; printf "<%s>" $((x *= 2)) $x'
compare 'x=5; printf "<%s>" $((x /= 2)) $x'
compare 'x=5; printf "<%s>" $((x %= 2)) $x'
compare 'x=5; printf "<%s>" $((x <<= 2)) $x'
compare 'x=5; printf "<%s>" $((x >>= 1)) $x'
compare 'x=5; printf "<%s>" $((x &= 3)) $x'
compare 'x=5; printf "<%s>" $((x |= 8)) $x'
compare 'x=5; printf "<%s>" $((x ^= 3)) $x'
compare 'printf "<%s>" $((a = b = 4)) $a $b'
compare 'x=0; printf "<%s>" $((x && (x = 1))) $x'
compare 'x=0; printf "<%s>" $((x || (x = 1))) $x'
compare 'x=0; printf "<%s>" $((1 ? x = 2 : 3)) $x'
compare 'x=0; printf "<%s>" $((0 ? x = 2 : 3)) $x'

# The parentheses do not pair up, so these are command substitutions.
compare 'printf "<%s>" $((echo a) | cat)'
compare 'printf "<%s>" $((echo a); (echo b))'
compare 'printf "<%s>" $((echo a); echo b)'

# Errors
compare_error 'printf "<%s>" $((1/0))'
compare_error 'printf "<%s>" $((1%0))'
compare_error 'printf "<%s>" $((1+))'
compare_error 'printf "<%s>" $((08))'
compare_error 'printf "<%s>" $((1 1))'
compare_error 'printf "<%s>" $((3++))'

# Bash wraps around on overflow, we do not.
status=0
"$shell" -c 'printf "<%s>" $((9223372036854775807+1))' >"$results/ours" \
    2>"$results/ours.err" || status=$?
test "$status" -eq 1 || fail "overflow status $status" "$status"
test "$(wc -l <"$results/ours.err")" -eq 1 || fail diagnostics overflow

# A shift count that is out of range is an error, Bash masks it.
status=0
"$shell" -c 'printf "<%s>" $((1 << 64))' >"$results/ours" \
    2>"$results/ours.err" || status=$?
test "$status" -eq 1 || fail "shift count status $status" "$status"
test "$(wc -l <"$results/ours.err")" -eq 1 || fail diagnostics "shift count"

# A long expression fails with one message, it does not crash the shell.
deep=$(awk 'BEGIN { for (i = 0; i < 100000; i++) printf "- " }')
status=0
printf 'echo $(( %s1))\n' "$deep" | "$shell" >"$results/ours" \
    2>"$results/ours.err" || status=$?
test "$status" -eq 1 || fail "long signs status $status" "$status"
test "$(wc -l <"$results/ours.err")" -eq 1 || fail diagnostics "long signs"

deep=$(awk 'BEGIN { for (i = 0; i < 100000; i++) printf "1?2:" }')
status=0
printf 'echo $(( %s3))\n' "$deep" | "$shell" >"$results/ours" \
    2>"$results/ours.err" || status=$?
test "$status" -eq 1 || fail "long conditionals status $status" "$status"
test "$(wc -l <"$results/ours.err")" -eq 1 || fail diagnostics "long conditionals"

deep=$(awk 'BEGIN { for (i = 0; i < 100000; i++) printf "x=" }')
status=0
printf 'echo $(( %s1))\n' "$deep" | "$shell" >"$results/ours" \
    2>"$results/ours.err" || status=$?
test "$status" -eq 1 || fail "long assignments status $status" "$status"
test "$(wc -l <"$results/ours.err")" -eq 1 || fail diagnostics "long assignments"

# Deep nesting ends with one diagnostic, and soon.
nested() {
    awk -v n="$1" 'BEGIN { printf "echo "; for (i = 0; i < n; i++) printf "$(("
        printf "1"; for (i = 0; i < n; i++) printf "))"; print "" }'
}
nested 50 >"$results/deep"
test "$("$shell" <"$results/deep")" = 1 || fail output 'nested 50 times'
nested 20000 >"$results/deep"
if "$shell" <"$results/deep" >"$results/ours" 2>"$results/ours.err"; then
    fail status 'nested 20000 times'
fi
test "$(wc -l <"$results/ours.err")" -eq 1 || fail diagnostics 'nested 20000 times'
