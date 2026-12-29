"""Check aliases that are typed at the terminal."""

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
    os.environ.update(TERM="dumb", INPUTRC="/dev/null", HISTFILE="")
    os.execv(shell, [shell])


def until(pattern):
    result = b""
    deadline = time.monotonic() + 8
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
    """Type a line; what it prints is followed by a prompt on a new line."""
    os.write(terminal, line + b"\r")
    return until(pattern)


END = rb"\n[^\n]*" + re.escape(PROMPT)
try:
    until(re.escape(PROMPT))
    enter(b"alias greet42='echo said' open='echo \"first'", END)
    enter(b"greet42 $((40+2))", rb"\nsaid 42\r" + END)
    # The alias opens a quote, so the shell asks for the rest.
    enter(b"open", rb"\n[^\n]*> ")
    enter(b"second\"", rb"\nfirst\r\nsecond\r" + END)
    # The history has what was typed, not what it became.
    out = enter(b"fc -ln -2 -2", rb"greet42 \$\(\(40\+2\)\)\r" + END)
    assert b"echo said" not in out, out
    enter(b"fc -s greet42", rb"\nsaid 42\r" + END)
    enter(b"unalias greet42", END)
    enter(b"greet42 || echo gone$((1+1))", rb"\ngone2\r" + END)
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
        os.waitpid(pid, 0)
    os.close(terminal)
