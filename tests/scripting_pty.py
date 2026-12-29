"""Check compound commands that are typed at the terminal, and stopping them."""

import errno
import os
import pty
import re
import select
import signal
import sys
import time


PROMPT = b"42sh$ "
shell = os.path.abspath(sys.argv[1])
pid, terminal = pty.fork()
if pid == 0:
    # A background job of a script ignores it, and so would the commands here.
    signal.signal(signal.SIGINT, signal.SIG_DFL)
    os.environ.update(TERM="dumb", INPUTRC="/dev/null", HISTFILE="")
    os.environ["SELF"] = shell
    os.execv(shell, [shell])


def until(pattern, seconds=8):
    result = b""
    deadline = time.monotonic() + seconds
    while not re.search(pattern, result):
        remaining = deadline - time.monotonic()
        if remaining <= 0 or not select.select([terminal], [], [], remaining)[0]:
            raise AssertionError((pattern, result))
        try:
            chunk = os.read(terminal, 4096)
        except OSError as error:
            if error.errno != errno.EIO:
                raise
            chunk = b""
        if not chunk:
            raise AssertionError((pattern, result))
        result += chunk
    return result


def enter(line, pattern):
    """Type a line and wait for what it prints."""
    os.write(terminal, line + b"\r")
    return until(pattern)


def start(line):
    """
    Type a line that goes on, and let it start. Its output has to be read: until
    then macOS holds up the shell where it sets the terminal.
    """
    os.write(terminal, line + b"\r")
    output = until(rb"\r\n")
    time.sleep(0.4)
    return output


def stop(key):
    """
    Type a key that stops what runs, and wait for the prompt. A key that comes
    just as a command starts or ends can be lost, so it is typed again.
    """
    time.sleep(0.2)
    for _ in range(4):
        os.write(terminal, key)
        try:
            return until(END, 2)
        except AssertionError as error:
            missed = error
    raise missed


END = rb"\n[^\n]*" + re.escape(PROMPT)
MORE = rb"\n[^\n]*> "
try:
    until(re.escape(PROMPT))
    # The shell asks for the rest of a compound.
    enter(b"for i in 1 2", MORE)
    enter(b"do", MORE)
    enter(b"echo said$((i+40))", MORE)
    enter(b"done", rb"\nsaid41\r\nsaid42\r" + END)
    enter(b"greet() {", MORE)
    enter(b"case $1 in", MORE)
    enter(b"a) echo got$((1+1));;", MORE)
    enter(b"esac; }", END)
    enter(b"greet a", rb"\ngot2\r" + END)

    # Functions are completed, also behind a reserved word.
    enter(b"if gree\ta; then gree\ta; fi", rb"\ngot2\r\ngot2\r" + END)

    # Ctrl-C ends a loop, whether a child or the shell itself is at work.
    enter(b"while true; do echo turn$((1+1)); sleep 30; done; echo no$((1+1))", rb"\nturn2\r\n")
    out = stop(b"\x03")
    assert b"turn2" not in out and b"no2" not in out, out
    enter(b"echo $?", rb"\n130\r" + END)
    enter(b"echo busy$((1+1)); while test 1 = 1; do x=1; done; echo no$((1+1))", rb"\nbusy2\r\n")
    out = stop(b"\x03")
    assert b"no2" not in out, out
    enter(b"echo $?", rb"\n130\r" + END)
    enter(b"f() { while true; do sleep 30; done; }; echo in$((1+1)); f; echo no$((1+1))",
        rb"\nin2\r\n")
    out = stop(b"\x03")
    assert b"no2" not in out, out
    # Nothing is left of the call: a return is outside of any function.
    enter(b"return; echo out$?", rb"function\r\nout1\r" + END)

    # What is pasted behind it is dropped, whatever was interrupted.
    for line in (b"while test 1 = 1; do x=1; done", b"sleep 30; /bin/echo no$((1+1))",
                 b"for i in 1 2; do sleep 30; done", b"sleep 30 & wait; echo no$((1+1))"):
        enter(b"\x1b[200~echo up$((1+1)); " + line + b"\necho no$((1+1))\x1b[201~",
              rb"\nup2\r\n")
        out = stop(b"\x03")
        out += enter(b"echo then$((1+1))", rb"\nthen2\r" + END)
        assert b"no2" not in out, (line, out)

    # A failed expansion ends all that was read with it, but not the shell.
    enter(b"early() { echo ${1:?}; echo no$((1+1)); }", END)
    for line in (b"echo ${unset?}", b"early", b"for i in 1 2; do early; done", b"for i in ${unset?}; do :; done",
                 b"while test 1; do y=$((1/0)); done", b"case ${unset?} in *) ;; esac",
                 b"echo ${unset?} || echo no$((1+1))", b"{ echo no; } >${unset?}"):
        out = enter(line + b"; echo no$((1+1))", END)
        out += enter(b"echo status$?", rb"\nstatus1\r" + END)
        assert b"no2" not in out, (line, out)
    # What is pasted behind it still runs.
    enter(b"\x1b[200~early; echo no$((1+1))\necho then$((1+1))\x1b[201~", rb"\nthen2\r" + END)

    # read gets a line of the terminal. An interrupt ends it and all around it.
    os.write(terminal, b"read one two; echo \"<$one><$two>\"\r")
    time.sleep(0.3)
    enter(b"a\\", rb"\n> ")
    enter(b"b c d", rb"\n<ab><c d>\r" + END)
    os.write(terminal, b"while read one; do echo got$((1+1)); done; echo no$((1+1))\r")
    time.sleep(0.3)
    enter(b"a", rb"\ngot2\r\n")
    os.write(terminal, b"part")
    time.sleep(0.2)
    out = stop(b"\x03")
    out += enter(b"echo status$?", rb"\nstatus130\r" + END)
    assert b"no2" not in out, out

    # A failed exec leaves the shell as it is, with its handling of signals.
    enter(b"exec nosuch; echo went$((1+1))", rb"\nwent2\r" + END)
    os.write(terminal, b"sleep 30; echo no$((1+1))\r")
    time.sleep(0.4)
    out = stop(b"\x03")
    assert b"no2" not in out, out
    # Without a command it changes the shell.
    enter(b"exec 3>&1 >/dev/null; echo no$((1+1)); exec >&3 3>&-; echo back$((1+1))",
          rb"\nback2\r" + END)

    # Ctrl-Z stops the command and ends the loop around it.
    enter(b"for i in 1 2; do echo round$((i+1)); sleep 30; done", rb"\nround2\r\n")
    out = stop(b"\x1a")
    assert b"round3" not in out, out
    enter(b"jobs", rb"sleep 30\r" + END)
    enter(b"echo back$((1+1)); fg", rb"\nback2\r\nsleep 30")
    stop(b"\x03")

    # A command that only reports the status of an interrupt goes on.
    enter(b"for i in 1 2; do sh -c 'exit 130'; echo next$((i+1)); done",
        rb"\nnext2\r\nnext3\r" + END)
    # With a trap, Ctrl-C ends neither a loop nor the list around wait and read,
    # but still the line that is being written.
    enter(b"n=0; trap 'n=$((n+1)); echo T$((n+1))' INT", END)
    start(b"while test $n -lt 2; do test 1; done; echo end$((1+1))")
    os.write(terminal, b"\x03")
    until(rb"T2\r")
    os.write(terminal, b"\x03")
    until(rb"T3\r\nend2\r" + END)
    start(b"sleep 30 & wait; echo w$?")
    os.write(terminal, b"\x03")
    until(rb"T4\r\nw130\r" + END)
    start(b"read x; echo r$?")
    os.write(terminal, b"\x03")
    until(rb"T5\r\nr130\r" + END)
    os.write(terminal, b"echo no$((1+1))")
    until(rb"1\)\)")
    os.write(terminal, b"\x03")
    out = until(rb"T6\r" + END)
    assert b"no2" not in out, out
    enter(b"trap - INT; kill $!; wait $!; echo gone$?", rb"\ngone143\r\n[^$]*" + END)
    start(b"while test 1; do test 1; done; echo no$((1+1))")
    out = stop(b"\x03")
    assert b"no2" not in out, out
    # SIGTERM does not end an interactive shell, but its commands. A stopped one
    # goes on to end by it.
    os.kill(pid, signal.SIGTERM)
    enter(b"sh -c 'kill $$; echo no'; echo t$?", rb"\nt143\r" + END)
    start(b"sleep 30")
    stop(b"\x1a")
    enter(b"kill %+; sleep 0.3; jobs", rb"Terminated[^\n]*sleep 30\r" + END)
    # The trap runs before the next command.
    enter(b"trap 'echo U$((1+1))' USR1", END)
    os.kill(pid, signal.SIGUSR1)
    enter(b"echo then$((1+1))", rb"U2\r\nthen2\r" + END)

    # Without job control Ctrl-Z stops nothing, and Ctrl-C still ends the command.
    enter(b"set +m; fg", rb"no job control\r" + END)
    start(b"sleep 30; echo no$((1+1))")
    os.write(terminal, b"\x1a")
    time.sleep(0.2)
    out = stop(b"\x03")
    assert b"no2" not in out, out
    # What runs in the background goes on: at the prompt, and behind another command.
    enter(b"later() { sleep 2; echo function; }", END)
    for job, word in (
        (b"sh -c 'sleep 2; echo command' &", b"command"),
        (b"(sleep 2; echo subshell) &", b"subshell"),
        (b"sleep 2 | { cat; echo pipeline; } &", b"pipeline"),
        (b"later &", b"function"),
    ):
        out = enter(job, END)
        os.write(terminal, b"dropped")
        out += until(rb"dropped")
        os.write(terminal, b"\x03")
        out += until(END)
        out += start(b"sleep 30")
        out += stop(b"\x03")
        out += enter(b"wait $!; echo status$?", rb"\nstatus\d+\r")
        assert word + b"\r" in out, (job, out)
        assert b"status0" in out, (job, out)
    enter(b"set -m", END)
    # A script with job control ends when Ctrl-C ends its job.
    start(b"$SELF -c 'set -m; sleep 30; echo no'")
    out = stop(b"\x03")
    assert b"\nno\r" not in out, out
    enter(b"echo own$((1+1))", rb"\nown2\r" + END)
    # With notify the end of a job is told while a line is typed, which stays.
    enter(b"set -b; sleep 0.5 &", END)
    os.write(terminal, b"echo ty")
    until(rb"Done[^\n]*sleep 0.5 &\r\n[^\n]*echo ty")
    enter(b"ped", rb"\ntyped\r" + END)
    # Neither an unset parameter nor noexec ends an interactive shell.
    enter(b"set -un; echo $unset_one; echo no$((1+1))", rb"parameter not set\r" + END)
    enter(b"set +un -o ignoreeof; echo on$((1+1))", rb"\non2\r" + END)
    os.write(terminal, b"\x04")
    until(rb'use "exit"[^\n]*\r' + END)
    enter(b"set +o ignoreeof +b", END)

    # So does the shell after nesting too deeply.
    enter(b"deep() { deep; }; deep; echo no$((1+1))", rb"too deeply\r" + END)
    enter(b"echo still$((1+1))", rb"\nstill2\r" + END)
    # The parts of a pipeline and a substitution show the jobs of the shell.
    enter(b"sleep 30 &", END)
    enter(b"jobs | cat", rb"\n\[\d+\] \+ Running sleep 30 &\r" + END)
    enter(b"kill $(jobs -p %%); wait $!; echo gone$?", rb"\ngone143\r\n[^$]*" + re.escape(PROMPT))
    for stage in (b"(sleep 0.2 & wait; echo quiet)", b"{ sleep 0.2 & wait; echo quiet; }",
                  b"if true; then sleep 0.2 & wait; echo quiet; fi", b"quiet"):
        enter(b"quiet() { sleep 0.2 & wait; echo quiet; }", END)
        out = enter(stage + b" | cat", rb"\nquiet\r" + END)
        assert not re.search(rb"\[\d+\] \d", out), (stage, out)
    for stage in (b"(trap 'echo ended' EXIT; sh -c 'kill $PPID'; echo no) | cat",
                  b"{ trap 'echo ended' EXIT; sh -c 'kill $PPID'; echo no; } | cat"):
        out = enter(stage, rb"\nended\r" + END)
        assert b"\nno\r" not in out, (stage, out)
    for stage in (b"(echo $-)", b"{ echo $-; } | cat", b"echo $- | cat"):
        enter(stage, rb"\n[a-z]*i[a-z]*\r" + END)
    enter(b"set -o pipefail", END)
    start(b"sleep 30 | true")
    stop(b"\x03")
    enter(b"echo status$?", rb"\nstatus130\r" + END)
    enter(b"(sleep 1; exit 3) | true &", END)
    enter(b"wait $!; echo status$?", rb"\nstatus3\r")
    enter(b"set +o pipefail", END)
    # The quote stays open, and "!" in it is no event.
    enter(b"echo $'a", rb"\n> ")
    enter(b"b\\' !! c'", rb"\nb' !! c\r" + END)
    enter(b"case a in a) echo one$((1));&", rb"\n> ")
    enter(b"b) echo two$((2));; esac", rb"\none1\r\ntwo2\r" + END)
    os.write(terminal, b"exit 7\r")
    deadline = time.monotonic() + 8
    while time.monotonic() < deadline:
        done, status = os.waitpid(pid, os.WNOHANG)
        if done:
            pid = 0
            assert os.waitstatus_to_exitcode(status) == 7, status
            break
        if select.select([terminal], [], [], 0.05)[0]:
            try:
                os.read(terminal, 4096)
            except OSError as error:
                if error.errno != errno.EIO:
                    raise
    else:
        raise AssertionError("exit did not end the shell")
finally:
    if pid:
        os.kill(pid, signal.SIGKILL)
    os.close(terminal)
    if pid:
        os.waitpid(pid, 0)
print("scripting PTY: all cases passed")
