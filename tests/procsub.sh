#!/bin/sh
set -eu
shell=$1

# The path of a descriptor is not the same every time.
norm() {
    sed 's|/dev/fd/[0-9]*|/dev/fd/N|g'
}

test "$("$shell" -c 'cat <(echo x)')" = x
test "$("$shell" -c 'cat <(echo a) <(echo b)')" = "$(printf 'a\nb')"
test "$("$shell" -c 'cat < <(echo x)')" = x
test "$("$shell" -c 'cat 0< <(echo x)')" = x
test "$("$shell" -c 'diff <(echo a) <(echo b)' | head -n 1)" = '1c1'
test "$("$shell" -c 'cat <(cat <(echo nested))')" = nested
test "$("$shell" -c 'cat <(echo a | tr a-z A-Z)')" = A
test "$("$shell" -c 'cat <(echo "a b")')" = 'a b'
test "$("$shell" -c "cat <(echo 'a b')")" = 'a b'
test "$("$shell" -c 'cat <(echo $(echo sub))')" = sub
test "$("$shell" -c 'cat <(cat <<EOF
hello
EOF
)')" = hello
test "$("$shell" -c 'cat <(echo a
echo b)')" = "$(printf 'a\nb')"
test "$("$shell" -c 'cat <(echo x) | cat')" = x

# The end of the list is the one of the lexer, not of another scanner.
test "$("$shell" -c 'cat <(echo "$(echo ")")")')" = ')'
test "$("$shell" -c 'cat <(echo a # )
)')" = a
test "$("$shell" -c 'cat <(cat <<E
)
E
)')" = ')'
test "$("$shell" -c "cat <(cat <<E
it's
E
)")" = "it's"
test "$("$shell" -c 'cat <(echo `echo \`echo x\``)')" = x
test "$("$shell" -c 'cat <(echo ${x:-)})')" = ')'
test "$("$shell" -c 'echo $(cat <(echo sub))')" = sub
test "$("$shell" -c '{ cat <(echo g); }')" = g
test "$("$shell" -c 'echo <(echo x)' | norm)" = /dev/fd/N
test "$("$shell" -c 'echo pre<(echo)post' | norm)" = pre/dev/fd/Npost
test "$("$shell" -c 'echo a<(echo b)' | norm)" = a/dev/fd/N
test "$("$shell" -c 'x=<(echo); echo $x' | norm)" = /dev/fd/N
test "$("$shell" -c 'echo "<(echo x)"')" = '<(echo x)'
test "$("$shell" -c "echo '<(echo x)'")" = '<(echo x)'
test "$("$shell" -c 'x="<(echo y)"; echo $x')" = '<(echo y)'
test "$("$shell" -c 'echo x > >(cat); sleep 1')" = x
test "$("$shell" -c 'cat <(echo x); echo "$?"')" = "$(printf 'x\n0')"
test "$("$shell" -c 'cat <(false); echo "$?"')" = 0
test "$("$shell" -c 'true <(echo x); echo "$?"')" = 0
test "$("$shell" -c 'false <(echo x); echo "$?"')" = 1

# A descriptor of the command is never one that the command redirects.
test "$("$shell" -c 'echo <(echo x) 10</dev/null' | norm)" = /dev/fd/N
test "$("$shell" -c 'echo <(echo x) 10</dev/null' | grep -c '/dev/fd/10$')" = 0

# The rest of the line with "<<" is still part of the list, and several bodies
# follow in order. Both kinds of substitution use the same rule.
for list in 'cat <<A - <<B
)a
A
)b
B
' 'cat <<E; echo ")
("
)b
E
' 'cat <<\E
)b
E
' 'cat <<"E F"
)b
E F
' 'cat <<-E
	)b
	E
' 'cat <<E
)b
E' '(cat <<E) | cat
)b
E
' 'cat <<E # )
)b
E
'; do
    out=$("$shell" -c "cat <( $list)")
    test "${out%%b*}" = ')'
    test "$("$shell" -c "echo \"\$( $list)\"")" = "$out"
done
test "$("$shell" -c 'cat <<A - <(cat <<B
b)
B
)
a
A')" = 'a
b)'
test "$("$shell" -c 'echo $((echo a # )
) | cat)')" = a

# The lines of a list inside a list are not the body of the outer document.
test "$("$shell" -c 'cat <(cat <<A - <(cat <<B
b)
B
)
a)
A
)')" = 'a)
b)'

# A list does not see the substitutions of the command around it.
test "$("$shell" -c 'cat <(echo a) <(cat <(echo b) <(echo c))')" = 'a
b
c'
# A descriptor that the command copies is never taken for a substitution.
if "$shell" -c 'cat <(echo x) <&10' >/dev/null 2>&1; then
    exit 1
fi

# To the user the descriptor of a substitution is closed, however it is named.
for operand in 10 010 '"$N"' '${N:-3}' '$(echo 10)' '$((M+=1))'; do
    for command in "/bin/cat <(printf data) <&$operand" \
        "echo data <(true) <&$operand" "{ /bin/cat <&$operand; } < <(printf data)" \
        "/bin/echo data >(cat >/dev/null) >&$operand" \
        "echo data >(cat >/dev/null) >&$operand" \
        "{ echo data >&$operand; } > >(cat)"; do
        output=$("$shell" -c "N=10; M=9; $command && echo passed" 2>/dev/null) || :
        test -z "$output" || {
            printf 'procsub: %s gave %s\n' "$command" "$output" >&2
            exit 1
        }
    done
done

# One the user opened with that number is the user's, and so again afterwards.
mine=$(mktemp "${TMPDIR:-/tmp}/42sh-procsub.XXXXXX")
trap 'rm -f "$mine"' EXIT
echo mine >"$mine"
test "$("$shell" -c "N=10; { /bin/cat - <(echo data) <&\"\$N\"; } 10<$mine")" = 'mine
data'
test "$("$shell" -c "/bin/cat - <(echo data) 10<$mine <&010")" = 'mine
data'
test "$("$shell" -c "{ /bin/cat 10<$mine <&010; cat; } < <(echo data)")" = 'mine
data'
test "$("$shell" -c '{ { echo mine 10>&1 >&010; }; cat; } < <(echo data)')" = 'mine
data'
test "$("$shell" -c '{ { /bin/cat <(echo inner) <&010; } 10<&-; cat; } < <(echo data)' 2>/dev/null)" = data

# Once the redirections of an inner command end, the path in a variable leads
# to the substitution again, also if they failed or were nested.
for inner in '{ true; } 10<"$0"' 'echo inner 10<"$0" >/dev/null' \
    '{ true; } 10<&-' '{ true; } 10<"$0" 10<"$0"' \
    '{ true; } 10<"$0" 2>/dev/null 3</nonexistent' '{ true; } 11<"$0" 10<"$0"' \
    '{ { true; } 11<"$0" 12<"$0"; true; } 10<"$0"' \
    '{ { true; } 3<"$0"; cat <&010 >/dev/null; } 10<"$0"' \
    '{ { { echo inner 10<"$0"; cat; } < <(echo x) >/dev/null; }; } 10<&-'; do
    inner=$(printf '%s' "$inner" | sed "s|\"\$0\"|$mine|g")
    for script in "p=<(echo data) v=\$($inner; /bin/cat \"\$p\")" \
        "p=<(echo data) v=\$($inner; cat <\"\$p\")" \
        "p=<(echo da) q=<(echo ta) v=\$($inner; /bin/cat \$p \$q | tr -d '\\n')"; do
        test "$("$shell" -c "$script; echo \"\$v\"")" = data || {
            printf 'procsub: path lost by %s\n' "$script" >&2
            exit 1
        }
    done
done
test "$("$shell" -c "{ p=>(cat) v=\$({ true; } 10<$mine; echo data | tee \$p); echo \"\$v\"; } | cat")" = 'data
data'

# The operand is expanded once, after the redirections before it.
test "$("$shell" -c 'M=8; echo data <(true) <&$((M+=1)); echo $M' 2>/dev/null)" = 9
test "$("$shell" -c '{ echo data >"${v:=/dev/null}" <(true) >&${v:+3}; } 3>&1' | sed 's/ .*//')" = data

# A command substitution can still use a path that a variable gives it.
test "$("$shell" -c 'p=<(echo x) v=$(cat $p); echo "$v"')" = x
test "$("$shell" -c 'p=<(echo x) v=$(echo $( (cat "${p}") )); echo "$v"')" = x
test "$("$shell" -c 'export p; p=<(echo x) v=$(/bin/sh -c "cat \$0" "$p"); echo "$v"')" = x
test "$("$shell" -c '{ p=>(cat) v=$(echo x | tee $p); echo "$v"; } | cat')" = 'x
x'
while IFS= read -r source; do
    source=$(printf "$source")
    test "$("$shell" -c "p=<(echo x) v=\$($source
); echo \"\$v\"")" = x || {
        printf 'procsub: no descriptor for %s\n' "$source" >&2
        exit 1
    }
done <<'END'
cat "${q:-$p}"
cat "$(echo "it's" >/dev/null; echo "$p")"
echo `cat $p`
true # don't \\\ncat $p
sh <<E\n# it's\ncat $p\nE
cat $\\\np
q=$p; cat $q
export p; /bin/sh -c 'cat "$p"'
</dev/null export p; /bin/sh -c 'cat "$p"'
n=p; { a=1 export $n; }; /bin/sh -c 'cat "$p"'
echo $(export p; /bin/sh -c 'cat "$p"')
'export' p; /bin/sh -c 'cat "$p"'
"export" 'p'; /bin/sh -c 'cat "$p"'
ex'po'rt "p"; /bin/sh -c 'cat "$p"'
{ a=1 </dev/null \\export p; }; /bin/sh -c 'cat "$p"'
cmd=export; "$cmd" p; /bin/sh -c 'cat "$p"'
7>/dev/null export p; /bin/sh -c 'cat "$p"'
7>/dev/null 'export' p; /bin/sh -c 'cat "$p"'
cmd=export; 7>/dev/null "$cmd" p; /bin/sh -c 'cat "$p"'
07</dev/null a=1 8>>/dev/null export p; /bin/sh -c 'cat "$p"'
{ 7>&1 8>&7 ex"po"rt 'p'; }; /bin/sh -c 'cat "$p"'
true && 7>&1>/dev/null export 8>&- p; /bin/sh -c 'cat "$p"'
cmd='export p'; $cmd; /bin/sh -c 'cat "$p"'
e=ex; ${e}port p; /bin/sh -c 'cat "$p"'
$(echo export) p; /bin/sh -c 'cat "$p"'
`echo export` p; /bin/sh -c 'cat "$p"'
$nothing export p; /bin/sh -c 'cat "$p"'
echo $('export' p; /bin/sh -c 'cat "$p"')
echo "${q:-$(c=export; $c p; /bin/sh -c 'cat "$p"')}"
END

# A list waits for its own background children, and only for them.
test "$("$shell" -c 'cat <(/bin/sh -c "sleep 0.2; echo in; exit 5" & wait $!; echo $?)')" = 'in
5'
test "$("$shell" -c 'cat <(cat <(/bin/sh -c "sleep 0.1; echo a" & wait; echo b); echo c)')" = 'a
b
c'
test "$("$shell" -c '/bin/sh -c "exit 3" & p=$!
cat <(wait $p 2>/dev/null; echo $?); wait $p; echo $?')" = '127
3'
test "$("$shell" -c '{ echo x > >(cat; /bin/sh -c "sleep 0.1; echo late" & wait; echo end); } | cat')" = 'x
late
end'

# The scopes of the commands are paired, however deep the groups nest.
open=''
shut=''
depth=0
while [ "$depth" -lt 40 ]; do
    open="$open{ "
    shut="$shut }"
    depth=$((depth + 1))
done
test "$("$shell" -c "$open cat <(echo deep) 10>/dev/null; $shut")" = deep

# An unfinished substitution asks for more input.
status=0
"$shell" -c 'cat <(echo x' >/dev/null 2>&1 || status=$?
test "$status" = 2
