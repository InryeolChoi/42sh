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

# Command substitution
compare 'printf "<%s>" $(printf "a  b\\nc") "$(printf "a  b\\nc\\n\\n")" x`echo y z`'
compare 'printf "<%s>" $(echo "*.c") "$(echo "*.c")" $()'
compare 'v=$(echo "a  *"); printf "<%s>" "$v" ${v#$(echo a)} "${u:-$(echo "x  y")}"'
compare 'printf "<%s>" "${v:=$(echo set)}" "$v" ${v:-$(echo no >&2; echo no)}'
compare '$(echo printf "<%s>") a b'
compare '$(exit 3); printf "<%s>" "$?"'
compare 'false; $(); printf "<%s>" "$?"'
compare '$(exit 3) $none; printf "<%s>" "$?"'
compare 'A=$(exit 3) $(exit 4); printf "<%s>" "$?"'
compare 'A=1 $(exit 4); printf "<%s><%s>" "$?" "$A"'
compare 'A=$(exit 3) B=2; printf "<%s><%s>" "$?" "$B"'
compare 'A=$(exit 3) true; printf "<%s>" "$?"'
compare 'false; A=$none; printf "<%s>" "$?"'
compare 'export A=$(echo a b; exit 3); printf "<%s><%s>" "$?" "$A"'
compare 'A=${B:=$(echo d e)} /usr/bin/env true; printf "<%s>" "$B"'
compare 'printf "<%s>" "$(X=in; echo ${X} ${Y:=y})" "$X$Y"'

# Groups and subshells
compare '(printf "<%s>" *.c ${X:=in}); printf "<%s>" "$X"; { : ${X:=out}; } 2>/dev/null; printf "<%s>" "$X"'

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
compare '(printf %s ${x:?message}; printf no) || printf after'
compare 'v=$(printf %s ${x:?message}; printf no); printf "<%s>after" "$v"'
compare 'true | printf %s ${x:?message} || printf after'
status=0
printf 'echo ${x:?message}\necho after\n' | "$shell" >"$results/ours" 2>"$results/ours.err" || status=$?
test "$status" -eq 1 && test ! -s "$results/ours" || fail 'script input' "status $status"

# Redirections of builtins, groups and lone redirections are expanded by the
# shell, but those of external commands and subshells in the child.
OUT=$results/redirected
export OUT
compare 'echo hi >${x:=$OUT}; printf "<%s>" "$x"; cat "$OUT"'
compare 'P=1 echo hi >${x:=$OUT}; printf "<%s>" "$x"; cat "$OUT"'
compare 'export A=1 >${x:=$OUT}; printf "<%s>" "$x"'
compare '>${x:=$OUT}; printf "<%s>" "$x"'
compare 'A=1 >${x:=$OUT}; printf "<%s><%s>" "$x" "$A"'
compare '{ echo hi; } >${x:=$OUT} 2>&${y=1}; printf "<%s>" "$x" "$y"; cat "$OUT"'
compare '/bin/echo hi >${x:=$OUT}; printf "<%s>" "$x"; cat "$OUT"'
compare 'P=1 /bin/echo hi >${x:=$OUT}; printf "<%s>" "$x"; cat "$OUT"'
compare '(echo hi) >${x:=$OUT}; printf "<%s>" "$x"; cat "$OUT"'
compare 'echo hi >${x:=$OUT} | cat; printf "<%s>" "$x"; cat "$OUT"'
compare '/bin/cat <<E
${x:=a b}$x
E
printf "<%s>" "$x"'
compare 'cd . <<E
${x:=a b}
E
printf "<%s>" "$x"'
compare '{ /bin/cat; } <<E
${x:=a b}$x
E
printf "<%s>" "$x"'

compare_error 'echo hi >/dev/null${x:?message}; printf after'
compare_error 'P=1 echo hi >/dev/null${x:?message}; printf after'
compare_error 'export A=1 >/dev/null${x:?message}; printf after'
compare_error '>/dev/null${x:?message}; printf after'
compare_error 'A=1 >/dev/null${x:?message}; printf after'
compare_error '{ echo hi; } >/dev/null${x:?message} || printf after'
compare_error '{ { echo hi >/dev/null${x:?message}; printf no; } >/dev/null; printf no; }; printf after'
compare_error 'cd . <<E
${x:?message}
E
printf after'
compare_error '{ /bin/cat; } <<E
${x:?message}
E
printf after'
compare '/bin/cat </dev/null${x:?message}; printf after'
compare '/bin/cat </dev/null${x:?message} || printf failed'
compare 'P=1 /bin/cat </dev/null${x:?message}; printf after'
compare '(echo hi) >/dev/null${x:?message}; printf after'
compare 'echo hi >/dev/null${x:?message} | cat; printf after'
compare 'v=$(echo hi >/dev/null${x:?message}; printf no); printf "<%s>after" "$v"'
compare '/bin/cat <<E
${x:?message}
E
printf after'
compare 'echo hi >missing/file; printf after'
status=0
"$shell" -c '/bin/cat </dev/null${x:?message}' 2>"$results/ours.err" || status=$?
test "$status" -eq 1 && test "$(wc -l <"$results/ours.err")" -eq 1 ||
    fail diagnostics "external command, status $status"
