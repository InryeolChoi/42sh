#!/bin/sh
# Expansion through the executor. The fixture directory comes from
# tests/expansion.c; results are kept next to it.
set -eu
shell=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
results=$(cd "$2/.." && pwd)/expansion-results
mkdir -p "$results"
cd "$2"
HOME=/h
export HOME
fail() {
    printf 'expansion: %s: %s\n' "$1" "$2" >&2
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
# Same output as Bash, both fail (with their own status), and we say why.
compare_error() {
    theirs=0 ours=0
    LC_ALL=C bash --posix -c "$1" >"$results/bash" 2>"$results/bash.err" || theirs=$?
    LC_ALL=C "$shell" -c "$1" >"$results/ours" 2>"$results/ours.err" || ours=$?
    cmp "$results/bash" "$results/ours" || fail output "$1"
    test "$theirs" -ne 0 && test "$ours" -eq 1 || fail "status $ours" "$1"
    test "$(wc -l <"$results/ours.err")" -eq 1 || fail diagnostics "$1"
}

# Fields
compare 'v="a  b c"; printf "<%s>" $v "$v" x${v}y'
compare 'IFS=:; v=a::b:; printf "<%s>" $v'
compare 'IFS=; v="a b"; printf "<%s>" $v'
compare 'printf "<%s>" *.c [!a]* "*" \*x sub/*.c nothing*'
compare 'p="*.c"; printf "<%s>" $p "$p"'
compare 'printf "<%s>" ~ ~/x "~" a~'
# Bash 5.3 ignores a HOME assigned by the script here; POSIX does not.
test "$("$shell" -c 'HOME=/new; printf "<%s>" ~ ~/x')" = '</new></new/x>' || fail output 'HOME assigned'
compare 'c="printf <%s>"; $c one two'
compare 'v=abcabc; printf "<%s>" ${v#*b} ${v##*b} ${v%b*} ${v%%b*} ${#v} ${v:+set} ${w:-un set}'

# Zero fields
compare 'false; $none; printf "%s" "$?"'
compare '$none $none printf "<%s>" a $none b "$none"'
compare 'A=1 $none; printf "<%s>" "$A"'
compare 'false; A=$? $none; printf "<%s>" "$A"'
compare 'none=; $none >missing/file; printf "<%s>" "$?"'
compare '$none >/dev/null; printf shown'
compare '""; printf "<%s>" "$?"'

# Assignments
compare 'v="a  *"; w=$v; printf "<%s>" "$w"'
compare 'v=~/a:~:"~"; printf "<%s>" "$v"'
compare 'v="a b"; export X=$v; printf "<%s>" "$X"; /bin/sh -c "printf %s \"\$X\""'
compare 'e=export; v="a b"; $e X=$v; printf "<%s>" "$X"'
compare 'printf "<%s>" ${u:=k}; printf "<%s>" "$u"'
compare 'A=${B:=x} /usr/bin/env true; printf "<%s><%s>" "$A" "$B"'
compare 'A=${B:=x} echo hi; printf "<%s><%s>" "$A" "$B"'
compare 'A=${n:=x} n=y echo hi; printf "<%s><%s>" "$A" "$n"'
compare 'B=; A=${B:=x} echo hi; /bin/sh -c "printf \"<%s>\" \"\$B\""'

# Errors end the shell, or only the pipeline stage they are in.
compare_error 'printf before; printf %s ${x:?message}; printf after'
compare_error 'printf %s ${x:?message} || printf after'
compare_error 'A=${x:?message}; printf after'
compare_error 'A=${x:?message} true; printf after'
compare_error 'A=${x:?message} /usr/bin/env true; printf after'
compare_error 'A=${x:?message} export B=1; printf after'
compare_error 'export A=${x:?message}; printf after'
compare_error 'A=${x:?message} $none; printf after'
compare 'printf %s ${x:?message} | cat; printf after'
compare 'true | printf %s ${x:?message} || printf after'
status=0
printf 'echo ${x:?message}\necho after\n' | "$shell" >"$results/ours" 2>"$results/ours.err" || status=$?
test "$status" -eq 1 && test ! -s "$results/ours" || fail 'script input' "status $status"
