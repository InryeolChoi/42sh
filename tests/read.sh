#!/bin/sh
# read and getopts. Each case is a script and what it writes.
set -eu
shell=$1
count=0

check() {
    actual=$("$shell" -c "$1" 2>/dev/null) || true
    if [ "$actual" != "$2" ]; then
        printf 'read: %s\nwant: %s\ngot:  %s\n' "$1" "$2" "$actual" >&2
        exit 1
    fi
    count=$((count + 1))
}

# The last name gets the rest, and names without a field are empty.
check 'echo " a b  c " | { x=1; read x y; echo "$? <$x><$y>"; }' '0 <a><b  c>'
check 'echo a | { y=1; read x y; echo "<$x><$y>"; }' '<a><>'
check 'echo a::b:c | { IFS=: read x y z; echo "<$x><$y><$z>"; }' '<a><><b:c>'
check 'echo "a : b :" | { IFS=" :" read x y; echo "<$x><$y>"; }' '<a><b>'
check 'echo " a " | { IFS= read x; echo "<$x>"; }' '< a >'
# Only for this command.
check 'IFS=,; echo a:b,c | { IFS=: read x y; echo "<$x><$y><$IFS>"; }' '<a><b,c><,>'
# A backslash quotes the next byte and joins lines, unless -r is given.
check "printf 'a\\\\ b\\\\\\nc d\\n' | { read x y; echo \"<\$x><\$y>\"; }" '<a bc><d>'
check "printf 'a\\\\ b\\n' | { read -r x y; echo \"<\$x><\$y>\"; }" '<a\><b>'
check 'printf "a b;c" | { read -d ";" x; read -d";" y; echo "$? <$x><$y>"; }' '1 <a b><c>'
check 'printf "a\0b" | { read -r -d "" x; echo "<$x>"; }' '<a>'
check 'echo " a b " | { read; echo "<$REPLY>"; }' '< a b >'
# What was read before the end of the input counts, and what is behind the line stays.
check 'printf "a b" | { read x; echo "$? <$x>"; read x; echo "$? <$x>"; }' '1 <a b>
1 <>'
check 'printf "1\n2\n3\n" | { read x; cat; }' '2
3'
check 'printf "1 a\n2 b\n" | while read n w; do echo "$w$n"; done' 'a1
b2'
check 'read x <&-; test $? -gt 1 && echo error' error
check 'echo a | { read 1x; test $? -gt 1 && read y; echo "<$y>"; }' '<a>'
test "$(printf 'read x\ndata here\necho "<$x>"\n' | "$shell")" = '<data here>'
count=$((count + 1))

options='while getopts ab: o; do echo "$o ${OPTARG-none} $OPTIND"; done; echo "$? $o $OPTIND"'
check "set -- -a -bx -ab y z; $options" 'a none 2
b x 3
a none 3
b y 5
0 ? 5'
check "set -- -a -- -b; $options" 'a none 2
0 ? 3'
check "set -- - -a; $options" '0 ? 1'
check "set -- -c -b; $options" '? none 2
? none 3
0 ? 3'
check 'while getopts :b: o -c -b; do echo "$o $OPTARG"; done' '? c
: b'
# Setting OPTIND begins anew, also within an argument.
check 'getopts ab o -ab; getopts ab o -ab; echo $o; OPTIND=1; getopts ab o -ab; echo $o' 'b
a'
check 'getopts ab o -ab; OPTIND=1; getopts ab o -ab; echo $o' a
check 'f() { OPTIND=1; while getopts x o; do echo f$o; done; }; f -x -x; f -x' 'fx
fx
fx'
check 'echo $OPTIND; getopts a; test $? -gt 1 && getopts a 1x; test $? -gt 1 && echo error' '1
error'
test "$(OPTIND=5 "$shell" -c 'getopts a o -a; echo $o')" = a
count=$((count + 1))
echo "read: $count cases passed"
