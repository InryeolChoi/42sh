#!/bin/sh
# $'...', the ;& of case, pipefail, and the jobs that the parts of a pipeline and
# substitutions show. The expected results are those of bash --posix.
set -eu
case $1 in
    /*) shell=$1 ;;
    *) shell=$PWD/$1 ;;
esac
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
count=0

# Run a script in an empty directory and compare its output, with "status N" behind
# it unless that is 0.
check() {
    mkdir "$work/$count"
    cd "$work/$count"
    printf '%s\n' "$1" >../script
    "$shell" ../script >../out 2>../err </dev/null || echo "status $?" >>../out
    compare ../out "$@"
}

compare() {
    if [ "$(cat "$1")" != "$3" ]; then
        printf 'posix: %s\nwant: %s\ngot:  %s\n' "$2" "$3" "$(cat "$1")" >&2
        cat ../err >&2
        exit 1
    fi
    count=$((count + 1))
}

check 'echo $'\''a\tb'\''' 'a	b'
check 'echo $'\''it\'\''s'\'' $'\''\"q\"'\'' $'\''a\\b'\''' 'it'\''s "q" a\b'
check 'echo $'\''\x41\x4a!\101\60'\'' $'\''\x4'\''' 'AJ!A0 '
check 'echo $'\''a\zb'\''' 'a\zb'
check 'echo $'\''a\0b'\''c' 'ac'
check 'echo "$'\''a\tb'\''"' '$'\''a\tb'\'''
check 'echo "${x-$'\''a\tb'\''}"' '$'\''a\tb'\'''
check 'echo ${x-$'\''a  b'\''}' 'a  b'
check 'x=$'\''a\nb'\''; echo "$x"' 'a
b'
check 'echo $(echo $'\''a\'\''b'\'')' 'a'\''b'
check 'echo "$(echo $'\''a\'\''b'\'')"' 'a'\''b'
check 'case $'\''\t'\'' in $'\''\t'\'') echo m;; esac' 'm'
check 'echo $'\''*'\'' $'\''a b'\''' '* a b'
check 'echo $'\'''\''x' 'x'
check 'echo a$'\''b'\''c'\''d'\''' 'abcd'
check 'cat <<E
$'\''a'\''
$(echo $'\''b\'\''c'\'')
E' '$'\''a'\''
b'\''c'
check 'cat <<$'\''E'\''
$x
E' '$x'
check 'echo `echo $'\''a\'\''b'\''`' 'a'\''b'
check 'eval "echo \$'\''a\\tb'\''"' 'a	b'
check 'echo $'\''a
b'\''' 'a
b'
check 'echo $'\''a\
b'\''' 'a\
b'
check 'f() { echo $'\''a\'\''b'\''; }; f' 'a'\''b'
check 'echo $'\''a' 'status 2'
check 'x=a; echo ${x#$'\''a'\''}.' '.'
check 'echo $(( 1 + $'\''2'\'' ))' 'status 1'
check 'IFS=$'\'' \t\n'\''; echo a' 'a'
check 'echo $'\''\1012'\''' 'A2'
check 'alias q=$'\''echo \'\''a b\'\'''\''
q' 'a b'
check 'echo $'\''}'\'' ${x-$'\''}'\''}' '} }'
check 'echo '\''$'\''\'\''a'\''' 'status 2'
check 'echo \$'\''a'\''' '$a'
check 'echo $$'\''a'\'' | grep -c a' '1'
check 'echo "$"'\''a'\''' '$a'
check '(echo $'\'')'\'')' ')'
check 'echo $(echo $'\'')'\'')' ')'
check 'echo $'\''\x'\'' $'\''\xg'\''' '\x \xg'
check 'for i in $'\''a b'\'' c; do echo $i; done' 'a b
c'
check 'case a in a) echo 1;& b) echo 2;; c) echo 3;; esac' '1
2'
check 'case a in a) echo 1;& b) echo 2;& c) echo 3;; esac' '1
2
3'
check 'case a in a) echo 1;& esac' '1'
check 'case a in a) ;& b) echo 2;; esac' '2'
check 'case a in a) false;& b) ;; esac; echo $?' '0'
check 'case a in a) echo 1 ;& (b) echo 2 ;; esac' '1
2'
check 'for i in 1 2; do case a in a) break;& b) echo no;; esac; done; echo $i' '1'
check 'f() { case a in a) return 3;& b) echo no;; esac; }; f; echo $?' '3'
check 'echo $(case a in a) echo 1;& b) echo 2;; esac)' '1 2'
check 'case a in a) echo 1;&
b) echo 2
esac' '1
2'
check 'case b in a) echo 1;& b) echo 2;; esac' '2'
check 'echo a;& echo b' 'status 2'
check 'case a in a) echo 1; & b) echo 2;; esac' 'status 2'
check 'case a in a) sleep 0 & ;; esac; echo k' 'k'
check 'case a in a) echo 1;\
& b) echo 2;; esac' '1
2'
check 'set -e; case a in a) false;& b) echo no;; esac' 'status 1'
check 'set -o pipefail; false | true; echo $?' '1'
check 'set -o pipefail; (exit 3) | (exit 4) | true; echo $?' '4'
check 'set -o pipefail; true | true; echo $?' '0'
check 'set -o pipefail; true | (exit 2); echo $?' '2'
check 'false | true; echo $?' '0'
check 'set -o pipefail; ! false | true; echo $?' '0'
check 'set -e; set -o pipefail; false | true; echo no' 'status 1'
check 'set -o pipefail; set +o pipefail; false | true; echo $?' '0'
check 'set -o pipefail; false | true & wait $!; echo $?' '1'
check 'set -o pipefail; false | true & wait; echo $?' '0'
check 'set -o pipefail; false | true & wait %1; echo $?' '1'
check 'set -o pipefail; if false | true; then echo a; else echo b; fi' 'b'
check 'set -o pipefail; sh -c "kill \$\$" | true; echo $?' '143'
check 'set -o pipefail; (false | true); echo $?' '1'
check 'set -o pipefail; false | true | cat; echo $?' '1'
check 'set -o | grep pipefail' 'pipefail       	off'
check 'set +o | grep pipefail' 'set +o pipefail'
check 'set -eo pipefail; false | true || echo a; echo b' 'a
b'
check 'false | true & set -o pipefail; wait %1; echo $?' '0'
check 'set -m; set -o pipefail; false | true; echo $?' '1'
check 'alias a=b; alias a' 'a='\''b'\'''
check 'alias a=b c="d e"; alias' 'a='\''b'\''
c='\''d e'\'''
check 'alias a="it'\''s"; alias a' 'a='\''it'\''\'\'''\''s'\'''
check 'alias a=b; command -v a' 'alias a='\''b'\'''
check 'cd a b; echo $?' '2'
check 'cd -x; echo $?' '2'
check 'cd /none; echo $?' '1'
check 'type cd | cat' 'cd is a shell builtin'
check 'sleep 0.3 & jobs | wc -l' '       1'
check 'sleep 0.3 & jobs | grep -c sleep' '1'
check 'sleep 0.3 & x=$(jobs); echo "$x" | grep -c sleep' '1'
check 'sleep 9 & kill $(jobs -p); wait $!; echo $?' '143'
check 'sleep 0.3 & (jobs) | grep -c sleep' '0
status 1'
check 'sleep 0.3 & (jobs | grep -c sleep)' '0
status 1'
check 'sleep 0.3 & (sleep 0.2 & jobs | grep -c sleep)' '1'
check 'jobs | wc -l' '       0'
check 'sleep 0.2 & test $(jobs -p) = $! && echo same' 'same'
check 'sleep 9 & echo $(jobs %1) | grep -c sleep; kill $!' '1'
check 'sleep 0.2 & echo $(wait $!; echo $?)' '127'
check 'sleep 0.4 & { jobs; } | grep -c sleep' '0
status 1'
check 'sleep 0.4 & { sleep 0.3 & jobs; } | grep -c sleep' '1'
check 'sleep 0.4 & (x=$(jobs); echo "$x") | grep -c sleep' '0
status 1'
check 'sleep 0.4 & cat <(jobs) | grep -c sleep' '1'
check 'sleep 0.4 & jobs %1 | grep -c sleep' '1'
check 'sleep 9 & jobs -p | xargs kill; wait $!; echo $?' '143'
check 'sleep 0.3 & sleep 0.3 & jobs -p | wc -l' '       2'
check 'sleep 0.3 & echo $(jobs -l) | grep -c $!' '1'
check 'sleep 0.3 & if true; then jobs; fi | grep -c sleep' '0
status 1'
check 'cat <<$'\''a\tb'\''
$x
a	b
echo z' '$x
z'
check 'x=$(cat <<$'\''E'\''
$HOME
E
); echo "$x"' '$HOME'
check 'y=q; cat <($'\''echo'\'' '\''a\'\''b'\'')' 'status 2'
check 'case b in a) ;; b) echo b;& c) echo c;; d) echo d;; esac' 'b
c'
check 'x=$(case a in a) case b in b) echo i;& esac;& b) echo o;; esac); echo $x' 'i o'
check 'set -o pipefail; for i in 1 2; do (exit $i) | (exit 0); echo $?; done' '1
2'
check 'set -o pipefail; false | true && echo no || echo yes' 'yes'
check 'set -o pipefail; x=$(false | true); echo $?' '1'

echo "posix: $count cases passed"
