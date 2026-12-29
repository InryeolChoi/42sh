#!/bin/sh
set -eu
case $1 in
    /*) shell=$1 ;;
    *) shell=$PWD/$1 ;;
esac
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
cd "$work"
mkdir a b
base=$PATH

# check NAME EXPECTED SCRIPT, with a command t in both directories
check()
{
    for directory in a b; do
        printf '#!/bin/sh\necho %s\n' "$directory" >"$directory/t"
        chmod +x "$directory/t"
    done
    PATH=$work/a:$work/b:$base "$shell" -c "$3" >out 2>err || true
    printf '%s\n' "$2" >expected
    if ! cmp -s expected out; then
        echo "hash.sh: $1" >&2
        cat out err >&2
        exit 1
    fi
}

list="hits	command"
check 'counts' "a
$list
   1	$work/a/t
a
$list
   2	$work/a/t" 't; hash; t; hash'
check 'operands' "$list
   0	$work/a/t
1
0
2" 'hash t cd ./a/t; hash; hash nope; echo $?; hash -r; echo $?; hash -x; echo $?'
check 'emptied' 'a
hash: hash table empty' 't; hash -r; hash'
check 'the remembered file is used until it is gone' "b
a
b
$list
   1	$work/b/t
127" "/bin/mv a/t a/x; t; /bin/mv a/x a/t; hash t; t; /bin/mv a/t a/x; t; hash; /bin/mv b/t b/x; t; echo \$?"
check 'not executable any more' 'a
b' 't; chmod -x a/t; t'
check 'another PATH' 'a
b
hash: hash table empty' "t; PATH=$work/b:$base; t; export PATH=$work/a; hash"
check 'unset PATH' 'a
127' 't; unset PATH; t; echo $?'
check 'PATH of one command' "a
b
a
$list
   2	$work/a/t" "t; PATH=$work/b:$base t; t; hash"
check 'children' "a
a
hash: hash table empty
a
$list
   1	$work/a/t" '(t); t | cat; x=$(t); hash; t; (hash -r); hash'
check 'a directory that is not absolute' 'a
b
hash: hash table empty' 'PATH=.; cd a; t; cd ../b; t; hash'
check 'type' "a
t is hashed ($work/a/t)
t is $work/a/t
hash is a shell builtin" 't; type t; hash -r; type t hash'
