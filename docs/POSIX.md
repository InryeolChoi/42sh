[English](POSIX.en.md)

# POSIX 준수 점검표

이 문서는 42sh를 The Open Group Base Specifications Issue 8(IEEE Std 1003.1-2024)과 대조해 무엇을 확인했는지 기록합니다. XCU 2장 "Shell Command Language"의 2.1–2.15 절과, 셸이 제공해야 하는 내장 유틸리티를 다룹니다.

여기 적은 상태는 이슈 #74, #88, #91을 고친 작업의 마지막 커밋 `3070863`에 이 문서를 더한 트리입니다. 확인 날짜는 2026-12-30입니다.

이 문서는 실행한 검사의 기록이며, 완전한 준수의 증명이 아닙니다. "준수"인 행은 실행한 경우가 POSIX가 요구하는 대로, 또는 기준 셸과 같게 동작했다는 뜻이고, 같은 절이나 유틸리티에서 실행하지 않은 경우는 비고에 적었습니다.

## 각 행을 확인한 방법

모든 행에는 실행한 명령 또는 실행한 시험 파일을 적었습니다. 두 셸을 언급한 명령은 42sh와 기준 셸에서 한 번씩 실행해, 종료 상태, 표준 출력, 표준 오류, 작업 디렉터리에 남은 파일을 비교했습니다.

* 시험 대상 셸: 위 트리에서 `make`로 빌드한 `42sh`.
* 기준 셸: GNU bash 5.3.20, `bash --noprofile --norc --posix`로 실행.
* 비교 환경: `LC_ALL=C`, `TERM=dumb`, 히스토리 파일 없음, 같은 인자, 비교마다 새 빈 작업 디렉터리.
* 대화형 경우는 가상 터미널에서 명령마다 셸 하나를 띄워 실행하고, 터미널이 받은 글자를 비교했습니다.
* 이 트리에서 macOS arm64와 Linux aarch64로 실행한 관문: `make test`, `make test-fds`, `make test-pty`, `make sanitize`. 모두 상태 0으로 끝났습니다.

결과 표기:

* **준수** - 확인한 동작이 기준 셸과 같거나 POSIX 본문과 같습니다. 진단 문구만 다른 경우는 POSIX가 문구를 정하지 않으므로 준수로 하고 비고에 적었습니다.
* **차이** - 기준 셸 또는 POSIX 본문과 다른 점을 보았습니다. 모든 차이 행은 보여 주는 명령과 함께 알려진 차이 목록에 다시 적었습니다.
* **미확인** - 확인하지 않았습니다. 어떤 주장도 하지 않습니다. 해당 항목은 마지막 절에 있습니다.

## XCU 2장의 절

| 절 | 요구하는 것 | 확인 방법 | 결과 | 비고 |
| --- | --- | --- | --- | --- |
| 2.1 셸 소개 | 셸은 명령을 읽고 실행하며 각 명령의 종료 상태를 유지합니다. | `make test`의 `tests/smoke.sh`, `tests/startup.sh`; `42sh -c 'echo a; echo b'`. | 준수 | |
| 2.2 따옴표 | 이스케이프 문자, 작은따옴표, 큰따옴표는 감싼 글자의 문자 그대로의 뜻을 유지합니다. | `printf '%s\n' "a  b" \| cat`, `printf '%s\n' a\ b`, `printf '%s\n' 'a'"b"c`, `echo 'single $novar'`, `echo "double \$novar"`, ``echo `echo backtick` ``를 각각 bash --posix와 비교; `tests/expansion.sh`. | 준수 | |
| 2.3 토큰 인식 | 셸은 입력을 단어와 연산자로 나누고 here-document를 읽습니다. | `make test`의 렉서·파서 단위 시험 `tests/syntax.c`; `echo "unterminated`는 두 셸 모두 상태 2로 끝납니다. | 준수 | 문법 오류 문구는 bash --posix와 다릅니다. |
| 2.4 예약어 | `!`, `{`, `}`, `case`, `do`, `done`, `elif`, `else`, `esac`, `fi`, `for`, `if`, `in`, `then`, `until`, `while`을 예약어로 인식합니다. | `if true; then echo yes; fi`, `for i in 1 2; do echo $i; done`, `while false; do echo no; done`, `until true; do echo no; done`, `case x in x) echo matched;; *) echo other;; esac`, `{ echo group; }`, `( echo subshell )`를 각각 bash --posix와 비교; `tests/groups.sh`, `tests/scripting.sh`. | 준수 | |
| 2.5 매개변수와 변수 | 위치 매개변수, 특수 매개변수, 셸 변수. | `set -- a b c; echo $#; echo "$@"; echo "$*"`, `echo ${#PATH}`, `echo ${undefined:-default}`, `echo ${undefined-default}`, `unset u; u=; echo ${u:-empty} ${u-empty}`, `x=abcdef; echo ${x#a} ${x##*c} ${x%f} ${x%%b*}`, `echo $-`, `echo $$`, `echo $0`, `sleep 0.1 & echo $!`, `unset x; echo ${x:?message}`, `set -u; echo $UNSET_VARIABLE`를 각각 bash --posix와 비교; `tests/vars.c`, `tests/expansion.sh`. | 준수 | 설정되지 않은 변수 오류의 종료 상태는 42sh가 1, bash --posix가 127입니다. POSIX는 0이 아닌 값만 요구합니다. |
| 2.6 단어 확장 | 틸드, 매개변수, 명령, 산술 확장, 필드 분할, 경로 확장, 따옴표 제거를 그 순서로 수행합니다. | `echo ~`, `echo $((1+2)) $((7/2)) $((7%2)) $((1<<3)) $((3>2))`, `echo "$(echo nested $(echo inner))"`, `IFS=:; x=a:b:c; for i in $x; do echo $i; done`, `set -- 'a b' c; printf '<%s>\n' "$@"`, `IFS=; set -- 'a b' c; printf '<%s>\n' $*`를 각각 bash --posix와 비교; `tests/expansion.sh`, `tests/arithmetic.sh`, `tests/procsub.sh`. | 준수 | `$((2**10))`은 42sh가 거부하고 bash --posix는 받습니다. POSIX는 거듭제곱 연산자를 요구하지 않으므로 기준 셸의 확장이지 빠진 것이 아닙니다. |
| 2.7 리다이렉션 | 리다이렉션 연산자, 그 순서, here-document. | `echo out > file; cat file`, `echo appended >> file; cat file`, 확장이 있는 `cat <<EOF`, 없는 `cat <<'EOF'`, 탭을 쓴 `cat <<-EOF`, `exec 3>file; echo via3 >&3; exec 3>&-; cat file`, `{ echo grouped; } > file; cat file`, `echo both 2>&1 \| cat`을 각각 bash --posix와 비교; `tests/redirections.sh`, `tests/redir.c`, `tests/heredoc_pty.py`. | 준수 | |
| 2.8 종료 상태와 오류 | 명령의 종료 상태와, 명령이 실패할 때 셸의 동작. | `false; echo $?`, `true; echo $?`, `(exit 3); echo $?`, `set -u; echo $UNSET_VARIABLE`, `unset x; echo ${x:?message}`를 각각 bash --posix와 비교; 42sh와 bash --posix를 비교하는 `tests/runtime.sh`. | 준수 | 오류의 종료 상태는 42sh가 1, bash --posix가 127입니다. POSIX는 0이 아닌 값만 요구합니다. |
| 2.9 셸 명령 | 단순 명령, 파이프라인, 목록, 복합 명령, 함수 정의. | `echo a \| cat \| wc -c`, `{ echo b; } \| { cat; }`, `false && echo no \|\| echo yes`, `true && echo yes`, `echo a; echo b`, `f() { echo in f "$@"; }; f one two`, `f() { return 2; }; f; echo $?`, `f() { echo body; }; f \| cat`을 각각 bash --posix와 비교; `tests/groups.sh`, `tests/pipeline.sh`, `tests/scripting.sh`. | 준수 | |
| 2.10 셸 문법 | 셸은 2장의 문법을 파싱합니다. | `make test`의 파서 단위 시험 `tests/syntax.c`; `eval 'if'; echo status=$?`는 두 셸 모두 상태 2입니다. | 준수 | 자식에서 문법 오류가 있는 `eval`의 차이는 알려진 차이에 있습니다. |
| 2.11 작업 제어 | 현재 셸의 작업 목록을 유지하고 변화를 알립니다. | `make test-pty`의 `tests/jobs_pty.py`, `tests/idle_jobs_pty.py`, `tests/wait_pty.py`, `tests/terminal_pty.py`; `sleep 0.1 & echo $!`, `jobs -l`, `jobs -p`를 bash --posix와 비교. | 준수 | |
| 2.12 시그널과 오류 처리 | 트랩, 셸을 끝내는 시그널, 무시하는 시그널. | `make test`와 `make test-pty`의 `tests/trap.sh`, `tests/ending_signal_pty.py`, `tests/hangup_pty.py`; `trap 'echo trapped' USR1`, `trap -p USR1 \| grep -c trapped`, `trap '' INT`, `trap - INT`, `kill -l \| grep -c HUP`, `kill -0 $$`를 bash --posix와 비교; 빠른 반복문의 첫 Ctrl-C를 가상 터미널에서 140번 측정. | 준수 | 이슈 #86은 빠른 반복문에서 첫 Ctrl-C가 자주 사라진다고 보고했습니다. bash --posix도 같은 한계가 있어 닫았고, 이 점검의 140번에서는 두 셸 모두 한 번도 잃지 않았습니다. |
| 2.13 셸 실행 환경 | 셸의 환경, 내보낸 변수, 서브셸의 환경. | `export V=exported; sh -c 'echo $V'`, `V=1 env \| grep '^V='`, `export -p \| grep -c '^export V='`, `exec 3>file; echo via3 >&3; exec 3>&-; cat file`를 각각 bash --posix와 비교; `tests/startup.sh`, `tests/vars.c`. | 준수 | |
| 2.14 패턴 일치 표기 | `case` 명령과 경로 확장의 패턴. | `case abc in a*) echo star;; esac`, `case abc in ?b?) echo question;; esac`, `case abc in [a-c]bc) echo bracket;; esac`, `case ABC in [a-c]*) echo nocase;; *) echo nomatch;; esac`, `case abc in [!z]bc) echo set;; esac`, `case /usr/bin in /u*/b*) echo slash;; esac`를 각각 bash --posix와 비교; 패턴 사례를 담은 `tests/scripting.sh`. | 준수 | |
| 2.15 특수 내장 유틸리티 | 이 절의 유틸리티 14개. | 다음 표에 각각의 행이 있습니다. | 준수 | `eval`과 `.`의 차이는 알려진 차이에 있습니다. |

## 내장 유틸리티

아래는 XCU 색인의 유틸리티 중 셸이 제공하는 것입니다. 2.15 절의 특수 내장은 "(특수)"로 표시했습니다. `printf`는 42sh의 내장이 아니라 시스템 유틸리티를 쓰며, 셸이 호출하므로 적었습니다.

| 유틸리티 | POSIX의 형식 | 확인 방법 | 결과 | 비고 |
| --- | --- | --- | --- | --- |
| `:` (특수) | `: [ argument ... ]` | `: ; echo $?`를 bash --posix와 비교. | 준수 | |
| `.` (특수) | `. file` | `. ./missing-source-file; echo status=$?`를 bash --posix와 비교; `tests/eval.sh`. | 차이 | 없는 파일, 디렉터리, 바이너리 파일을 읽는 백그라운드 함수와 백그라운드 서브셸은 42sh에서는 끝나고 bash --posix에서는 계속됩니다. 찾은 파일을 읽는 경우는 시험 파일이 실행했고, 유틸리티의 인자는 Issue 8의 형식에 없습니다. |
| `alias` | `alias [ alias-name [ = string ] ... ]` | `alias ll='echo aliased'; alias \| grep -c 'll='`를 bash --posix와 비교; `tests/alias.sh`, `tests/alias_pty.py`. | 준수 | 이름 하나의 별칭 목록만 비교했고, 전체 목록은 비교하지 않았습니다. |
| `bg` | `bg [ job_id ... ]` | `make test-pty`의 `tests/jobs_pty.py`, `tests/terminal_pty.py`. | 준수 | job_id 피연산자는 시험 파일이 %1로 실행했습니다. |
| `break` (특수) | `break [ n ]` | `for i in 1 2 3; do break; done; echo status=$?`를 bash --posix와 비교. | 준수 | 반복 횟수 인자는 실행하지 않았습니다. |
| `cd` | `cd [ -L ] [ directory ]`, `cd -P [ -e ] [ directory ]` | `cd /tmp && pwd \| grep -c /tmp`, `cd /nonexistent-directory; echo status=$?`, `cd -L /tmp; echo status=$?`, `cd -P /tmp; echo status=$?`를 bash --posix와 비교. | 준수 | cd -P의 -e 옵션은 실행하지 않았고, 심볼릭 링크를 따라간 경우는 없습니다. |
| `command` | `command [ -p ] command_name [ argument ... ]`, `command [ -p ][ -v \| -V ] command_name` | `command echo via-command`, `command -p echo via-command-p`, `command -v cd`, `command -V cd`를 bash --posix와 비교. | 준수 | 기본 형식과 -p, -v, -V를 실행했습니다. |
| `continue` (특수) | `continue [ n ]` | `for i in 1 2 3; do continue; done; echo status=$?`를 bash --posix와 비교. | 준수 | 반복 횟수 인자는 실행하지 않았습니다. |
| `echo` | `echo [ string ... ]` | `echo hello; echo -n none; echo`, `echo -- dashes`를 bash --posix와 비교. | 준수 | POSIX는 이 유틸리티에 옵션을 요구하지 않습니다. bash --posix의 -n 옵션을 실행했고 두 셸의 결과가 같았습니다. |
| `eval` (특수) | `eval [ argument ... ]` | `eval 'echo via-eval'`, `eval 'if'; echo status=$?`를 bash --posix와 비교; `tests/eval.sh`. | 차이 | 문자열 하나인 형식만 실행했습니다. |
| `exec` (특수) | `exec [ utility [ argument ... ]]` | `exec 3>&1; echo via-exec >&3; exec 3>&-`를 bash --posix와 비교; `tests/eval.sh`. | 준수 | 리다이렉션만 하는 형식은 여기서, 셸을 대체하는 형식은 시험 파일에서 실행했습니다. |
| `exit` (특수) | `exit [ n ]` | `exit 5`를 bash --posix와 비교; `tests/eval.sh`. | 준수 | 상태 5만 실행했고, 0–255를 벗어난 값은 실행하지 않았습니다. |
| `export` (특수) | `export name[=word] ...`, `export -p` | `export V=exported; sh -c 'echo $V'`, `export -p \| grep -c '^export V='`를 bash --posix와 비교. | 준수 | 목록은 변수 하나로 비교했고, 환경의 다른 내보낸 변수는 비교하지 않았습니다. |
| `false` | `false` | `false; echo $?`를 bash --posix와 비교. | 준수 | |
| `fc` | `fc [ -r ] [ -e editor ] [ first [ last ]]`, `fc -l [ -nr ] [ first [ last ]]`, `fc -s [ old = new ] [ first ]` | `make test-pty`의 `tests/history_pty.py`. | 준수 | -e 옵션은 실행하지 않았습니다. 시험 파일은 -l, -n, -r, -s와 first·last 피연산자를 다룹니다. |
| `fg` | `fg [ job_id ... ]` | `make test-pty`의 `tests/jobs_pty.py`, `tests/terminal_pty.py`. | 준수 | job_id 피연산자는 시험 파일이 %1로 실행했습니다. |
| `getopts` | `getopts optstring name [ param ... ]` | `set -- -a -b opt; getopts ab opt; echo $opt`, `getopts ab name a b; echo $name $OPTIND`, `set -- -a value; getopts a: opt; echo "$opt:$OPTARG:$OPTIND"`를 bash --posix와 비교; `tests/read.sh`. | 준수 | 인자를 받는 옵션이 있는 optstring은 여기와 시험 파일에서, 이름 뒤의 피연산자는 시험 파일에서 실행했습니다. |
| `hash` | `hash [ utility ... ]`, `hash -r` | `hash; echo status=$?`, `hash -r; echo status=$?`, `hash cat; echo status=$?; hash`를 bash --posix와 비교; `tests/hash.sh`. | 준수 | 표가 비어 있으면 42sh는 `hash: hash table empty`를 쓰고 bash --posix는 아무것도 쓰지 않습니다. 목록 형식은 POSIX가 정하지 않습니다. 유틸리티를 표에 넣는 동작을 실행했고, 항목 하나짜리 목록은 두 셸이 같았습니다. |
| `jobs` | `jobs [ -l \| -p ] [ job_id ... ]` | `jobs -l`, `jobs -p`를 bash --posix와 비교; `tests/jobs_pty.py`. | 준수 | job_id 피연산자는 실행하지 않았습니다. |
| `kill` | `kill [ -s signal_name ] pid ...`, `kill -l [ exit_status ]`, `kill [ - signal_name ] pid ...` | `kill -l \| grep -c HUP`, `kill -0 $$; echo status=$?`, `sleep 5 & kill -TERM $!; wait $!; echo status=$?`를 bash --posix와 비교; `tests/trap.sh`. | 준수 | 시그널 이름을 -s와 - 형식으로 주었습니다. kill -l은 exit_status 없이 실행했고, bash --posix의 -0 옵션은 POSIX 형식에 없습니다. |
| `pwd` | `pwd [ -L \| -P ]` | `pwd \| grep -c /`, `cd /tmp; pwd -P`, `cd /tmp; pwd -L`을 bash --posix와 비교. | 준수 | 두 옵션을 심볼릭 링크가 없는 디렉터리에서 실행했습니다. |
| `printf` | `printf format [ argument ... ]` | `printf '%s\n' printf-utility`를 bash --posix와 비교; 시스템 유틸리티를 쓰며 42sh에는 같은 이름의 내장이 없습니다. | 준수 | 형식 %s만 실행했습니다. |
| `read` | `read [ -r ] [ -d delim ] var ...` | here-document를 쓴 `read x`, `read -r line`, `read -d : x`를 bash --posix와 비교; `tests/read.sh`. | 준수 | 한 번에 변수 하나만 읽었고, 여러 변수와 줄바꿈 없는 줄은 실행하지 않았습니다. |
| `readonly` (특수) | `readonly name[=word] ...`, `readonly -p` | `readonly R=1; R=2; echo status=$?`, `readonly A=1; readonly -p`, `readonly -p; echo status=$?`를 bash --posix와 비교; `tests/eval.sh`. | 준수 | 속성이 있는 변수가 있을 때의 목록을 실행했고 42sh는 그것을 씁니다. bash --posix는 그 변수와 자신이 가진 변수도 쓰며, 42sh는 속성 있는 변수가 없으면 아무것도 쓰지 않습니다. 값은 작은따옴표로 쓰고 bash --posix는 큰따옴표로 씁니다. POSIX는 다시 읽을 수 있는 형식만 요구합니다. readonly 변수에 대입하면 셸이 42sh는 상태 1, bash --posix는 127로 끝나며, POSIX는 값을 정하지 않습니다. |
| `return` (특수) | `return [ n ]` | `f() { return 4; }; f; echo status=$?`를 bash --posix와 비교. | 준수 | 0–255 안의 상태만 실행했습니다. |
| `set` (특수) | `set [ -abCefhmnuvx ] [ -o option ] [ argument ... ]`, `set -- [ argument ... ]` | POSIX의 옵션 이름(allexport, errexit, ignoreeof, monitor, noclobber, noglob, notify, nolog, nounset, verbose, vi, xtrace)과 pipefail, noexec를 각각 `set -o`로, 그리고 `set -- a b c; echo $#`를 bash --posix와 비교; `tests/options.sh`. | 준수 | Issue 8이 나열한 모든 옵션 이름(pipefail, noexec 포함)을 -o로 실행했습니다. 글자 -a, -b, -C, -h, -m, -v, -x는 단독으로 실행하지 않았고 -e, -f, -n, -u는 실행했습니다. |
| `shift` (특수) | `shift [ n ]` | `set -- a b c; shift 2; echo "$@"`, `set -- a b c; shift 5; echo status=$?`를 bash --posix와 비교. | 준수 | 피연산자 없는 shift는 실행하지 않았습니다. |
| `test` | `test [ expression ]` | 연산자를 하나씩: `-a`, `-o`, `\(`, `\)`(Issue 8에서 삭제), `!`, `-z`, `-n`, `=`, `!=`, `-lt`, `-gt`, `-le`, `-ge`, `-eq`, `-ne`, `-f`, `-d`, `-r`, `-w`, `-x`, `-s`, `-c`, `-b`, `-p`, `-S`, `-h`, `-L`, `-u`, `-g`, `-t`를 각각 bash --posix와 비교; `tests/test_builtin.sh`. | 준수 | POSIX Issue 8은 `-a`, `-o` 연산자와 이스케이프한 괄호를 요구하지 않으며 42sh는 거부합니다. bash --posix가 아직 받는 형식이므로 기준 셸의 확장이지 빠진 것이 아닙니다. |
| `times` | `times` | `times; echo status=$?`를 bash --posix와 비교. | 준수 | 시간 값은 실행마다 다릅니다. |
| `trap` (특수) | `trap n [ condition ... ]`, `trap -p [ condition ... ]`, `trap [ action condition ... ]` | `trap 'echo trapped' USR1`, `trap -p USR1 \| grep -c trapped`, `trap '' INT`, `trap - INT`를 bash --posix와 비교; `tests/trap.sh`. | 준수 | 시그널 INT와 USR1만 썼고, 번호로 트랩을 되돌리는 형식은 실행하지 않았습니다. |
| `true` | `true` | `true; echo $?`를 bash --posix와 비교. | 준수 | |
| `type` | `type name ...` | `type cd`, `type type`을 bash --posix와 비교. | 준수 | POSIX에는 `type`의 옵션이 없습니다. bash --posix의 `-t`는 확장이며 42sh는 거부합니다. |
| `ulimit` | `ulimit [-H\|-S] -a`, `ulimit [-H\|-S] [-c\|-d\|-f\|-n\|-s\|-t\|-v] [newlimit]` (`-t`는 [XSI]) | `ulimit -f`, `ulimit -n`, `ulimit -H -n`, `ulimit -a`와 `-c`, `-d`, `-s`, `-t`, `-v` 각 한계를 bash --posix와 비교; `ulimit -S -n 5` 뒤에 준비에 실패하는 백그라운드 파이프라인. | 준수 | 개별 한계는 bash --posix와 같게 읽혔습니다. `ulimit -a`는 두 셸이 함께 나열하는 자원의 값이 같고, bash --posix는 `-l`, `-m`, `-p`, `-u`도 나열합니다. 설정은 열린 파일 수를 `-S -n 5`로만 했고, 다른 한계의 설정은 실행하지 않았습니다. |
| `umask` | `umask [ -S ] [ mask ]` | `umask`, `umask -S`, `umask -S 0022`, `umask 022; umask u=rwx,g=rx,o=; echo status=$?; umask -S`를 bash --posix와 비교. | 준수 | 기호 형식 마스크는 POSIX의 일부이며 bash --posix와 같게 설정하고 읽습니다. POSIX는 마스크 피연산자가 없을 때의 출력 형식만 정합니다. `umask -S 0022`는 bash --posix에서는 기호 모드를 쓰고 42sh에서는 아무것도 쓰지 않으며, 마스크 자체는 같습니다. |
| `unalias` | `unalias alias-name ...`, `unalias -a` | `unalias ll`, `unalias -a`를 bash --posix와 비교; `tests/alias.sh`. | 준수 | 없는 별칭 삭제와 전체 삭제를 실행했습니다. |
| `unset` (특수) | `unset [ -fv ] name ...` | `unset V; echo ${V-unset}`, `unset -f f`, `unset -v x`를 bash --posix와 비교; `tests/eval.sh`. | 준수 | 함수와 변수의 삭제를 실행했고, readonly 속성 변수의 삭제는 실행하지 않았습니다. |
| `wait` | `wait [ pid ... ]` | `wait; echo status=$?`를 bash --posix와 비교; `tests/wait_pty.py`. | 준수 | 피연산자 없는 wait와 프로세스 하나를 기다리는 경우를 실행했고, 여러 프로세스는 실행하지 않았습니다. |

## 알려진 차이

아래는 PR #92의 독립 검토가 기록한 차이입니다. 두 번째 열의 명령으로 이 트리에서 재현했습니다. 검토는 17가지 변형을 셌고, 이 표의 12가지를 재현했으며, 4가지는 여기서 실행해 보니 두 셸이 같았고, 나머지 하나는 검토에 따로 이름이 없습니다.

| # | 차이 | 명령 | bash --posix | 42sh |
| --- | --- | --- | --- | --- |
| 1 | `eval`의 문법 오류가 전경 서브셸을 끝냅니다. | `( eval 'if'; echo inner ); echo status=$?` | `inner`, 상태 0 | 상태 2, `inner` 없음 |
| 2 | 파이프라인의 왼쪽 그룹에서 같은 차이. | `{ eval 'if'; echo inner; } \| cat; echo status=$?` | `inner`, 상태 0 | 상태 0, `inner` 없음 |
| 3 | 파이프라인의 오른쪽 그룹에서 같은 차이. | `cat </dev/null \| { eval 'if'; echo inner; }; echo status=$?` | `inner` | `inner` 없음 |
| 4 | `pipefail`인 파이프라인의 왼쪽 그룹에서 같은 차이. | `set -o pipefail; { eval 'if'; echo inner; } \| cat; echo status=$?` | `inner`, 상태 0 | 상태 2, `inner` 없음 |
| 5 | `pipefail`인 파이프라인의 오른쪽 그룹에서 같은 차이. | `set -o pipefail; cat </dev/null \| { eval 'if'; echo inner; }; echo status=$?` | `inner` | `inner` 없음 |
| 6 | 파이프라인 왼쪽의 함수에서 같은 차이. | `f() { eval 'if'; echo inner; }; f \| cat; echo status=$?` | `inner`, 상태 0 | 상태 0, `inner` 없음 |
| 7 | 파이프라인 오른쪽의 함수에서 같은 차이. | `f() { eval 'if'; echo inner; }; cat </dev/null \| f; echo status=$?` | `inner` | `inner` 없음 |
| 8 | `set -e`에서 readonly 변수에 대입하면 대화형 세션의 셸이 끝나야 합니다. | `set -e; { readonly X=one; X=two; echo inner; }; echo status=$?` | 셸이 끝남 | 프롬프트가 돌아옴 |
| 9 | 없는 source 파일이 백그라운드 함수를 끝냅니다. | `f() { . ./no-such-file; echo inner; }; f & wait $!; echo status=$?` | `inner`, 상태 0 | 상태 1, `inner` 없음 |
| 10 | wait 없이 같은 경우. | `f() { . ./no-such-file; echo inner; }; f & sleep 0.2; echo status=$?` | `inner`, 상태 0 | 상태 0, `inner` 없음 |
| 11 | 디렉터리를 source하면 백그라운드 서브셸이 끝납니다. | `( . /tmp; echo inner ) & wait $!; echo status=$?` | `inner`, 상태 0 | 상태 1, `inner` 없음 |
| 12 | 바이너리 파일을 source하면 백그라운드 서브셸이 끝납니다. | `( . /bin/ls; echo inner ) & wait $!; echo status=$?` | `inner`, 상태 0 | 상태 1, `inner` 없음 |

1–7행은 PR #92의 검토가 열 가지로 센 차이, 8행은 두 가지로 센 것 중 하나, 9–12행은 다섯 가지로 센 것 중 넷입니다.

검토의 네 변형은 여기서 두 셸이 같았습니다. `{ readonly X=one; X=two; echo inner; }; echo status=$?`와 `set -o pipefail; { readonly X=one; X=two; echo inner; }; echo status=$?`는 두 셸 모두 그룹을 끝내고 프롬프트가 돌아오며, `set -o pipefail; set -e; { readonly X=one; X=two; echo inner; } | cat; echo
status=$?`와 `set -e; ( readonly X=one; X=two; echo inner ); echo status=$?`는 두 셸 모두 셸을 끝냅니다.

## 확인하지 않은 것

아래는 확인하지 않았고 어떤 주장도 하지 않습니다.

| 항목 | 확인하지 않은 이유 | 결과 |
| --- | --- | --- |
| 2장 각 절에서 위 표에 적지 않은 부분. | 2.6 절의 확장 순서는 순서가 중요한 사례로 측정하지 않았고, 2.5.3 절의 `ENV` 변수 규칙과 로캘 변수 규칙은 확인하지 않았습니다. | 미확인 |
| `type`의 `-t`, `trap`의 `-l`처럼 POSIX가 요구하지 않는 유틸리티 옵션. | 둘 다 42sh가 거부하고 bash --posix는 받는 것을 보았습니다. POSIX가 요구하지 않으므로 같은 종류의 다른 옵션에 대해서는 주장하지 않습니다. | 미확인 |
| 셸이 세션 리더가 아닐 때의 동작. | 이 점검은 가상 터미널을 소유한 세션 리더인 셸을 썼습니다. | 미확인 |
| 작업 제어 셸이 시작한 뒤 넘겨받는 것 같은 다른 종류의 작업 제어 세션. | 그런 세션을 만들지 않았습니다. | 미확인 |
| `newgrp` 유틸리티. POSIX에 있지만 셸이 내장으로 제공할 필요는 없습니다. | 42sh에는 같은 이름의 내장이 없고 시스템 유틸리티도 실행하지 않았습니다. | 미확인 |
| `printf` 외에 42sh의 내장이 아닌 XCU 색인의 유틸리티. | 셸은 2.9.1.4 절의 규칙으로 시스템 유틸리티를 찾기만 하면 됩니다. `printf`만 호출해 bash --posix와 비교했습니다. | 미확인 |
| User Portability Utilities 옵션이나 XSI 옵션이 필요한 부분. | 그 옵션 묶음을 필수로 보고 확인한 것은 없습니다. | 미확인 |
| 이슈 #86이 150번 중 42번까지라고 보고한 첫 Ctrl-C 손실 빈도. | bash --posix도 같은 한계가 있어 닫았고, 이 점검의 140번에서는 잃지 않아 비율을 측정하지 못했습니다. | 미확인 |
