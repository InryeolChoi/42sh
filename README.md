[English](README.en.md)

# 42sh

42 과제 `42sh`(v5.0)를 C로 처음부터 구현한 UNIX 셸입니다. 다른 셸의 코드를 가져오지 않았고, 동작의 기준은 POSIX, 비교 도구는 Bash입니다.

## 빌드와 실행

C11 컴파일러, `make`, readline이 필요합니다.

| 환경 | readline 설치 |
| --- | --- |
| macOS | `brew install readline` |
| Ubuntu | `sudo apt-get install libreadline-dev` |

```sh
make
./42sh
./42sh -c 'echo "$0 $1"' name arg
./42sh script.sh
```

`make clean`, `make fclean`, `make re`도 사용할 수 있습니다.

## 기능

- **기본:** 프롬프트, `PATH` 검색, 줄 편집, 리다이렉션(`>` `>>` `<` `<<` `>&` `<&`), 파이프, `;` `&&` `||`, 셸 변수와 환경 변수, `${?}`
- **작업 제어와 신호:** `&`, `jobs`, `fg`, `bg`, `wait`, `kill`, `trap`
- **확장:** 인용, 글로빙, 틸드, 매개변수 확장, 명령 치환, 산술 확장, 프로세스 치환
- **대화형:** 이력(`!!` `!n` `!word`, `fc`, Ctrl-R), 문맥 자동 완성, vi/emacs 편집 모드, 별칭, 명령 해시
- **스크립트:** `if`, `while`, `until`, `for`, `case`, 함수, 서브셸과 그룹
- **내장 명령:** `.` `:` `alias` `bg` `break` `cd` `command` `continue` `echo` `eval` `exec` `exit` `export` `false` `fc` `fg` `getopts` `hash` `jobs` `kill` `pwd` `read` `readonly` `return` `set` `shift` `test` `times` `trap` `true` `type` `ulimit` `umask` `unalias` `unset` `wait`

## 테스트

```sh
make test        # 단위 시험과 셸 스크립트 시험
make sanitize    # AddressSanitizer, UBSan으로 make test
make test-fds    # 파일 디스크립터 시험 (python3 필요)
make test-pty    # 가상 터미널 대화형 시험 (python3 필요)
```

GitHub Actions가 Ubuntu와 macOS에서 위 시험을 실행합니다.

## 알려진 한계

- POSIX 완전 준수는 확인하지 않았습니다.
- Linux에서는 자동 시험만 실행했고, 직접 써 보는 확인과 메모리 누수 검사는 하지 않았습니다.
- 그 밖의 문제는 [이슈](https://github.com/InryeolChoi/42sh/issues)에 있습니다.

## 문서

[Wiki](https://github.com/InryeolChoi/42sh/wiki) · [PRD](docs/PRD.md) · [요구사항](docs/REQUIREMENTS.md) · [구조](docs/ARCHITECTURE.md) · [진행 상황](PROGRESS.md)
