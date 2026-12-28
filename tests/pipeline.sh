#!/bin/sh
set -eu
shell=$1
test "$("$shell" -c 'printf "A\nB\n" | wc -l' | tr -d ' ')" = 2
test "$("$shell" -c "printf abc | tr a z | tr b y")" = zyc
test "$("$shell" -c "yes | head -n 3 | wc -l" | tr -d ' ')" = 3
test "$("$shell" -c 'true | false; printf "%s" "${?}"')" = 1
test "$("$shell" -c 'false | true; printf "%s" "${?}"')" = 0
