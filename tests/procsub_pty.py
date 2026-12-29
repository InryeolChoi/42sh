"""Verify that an unfinished process substitution asks for more input."""

import errno
import os
import pty
import re
import select
import signal
import sys
import time


PROMPT = b"42sh$ "
CONTINUATION = b"> "
shell = os.path.abspath(sys.argv[1])
pid, terminal = pty.fork()
if pid == 0:
    os.environ.update(TERM="xterm", INPUTRC="/dev/null")
    os.execv(shell, [shell])


def until(marker):
    result = b""
    deadline = time.monotonic() + 8
    while marker not in result:
        remaining = deadline - time.monotonic()
        if remaining <= 0 or not select.select([terminal], [], [], remaining)[0]:
            raise AssertionError((marker, result))
        try:
            chunk = os.read(terminal, 4096)
        except OSError as error:
            if error.errno != errno.EIO:
                raise
            chunk = b""
        if not chunk:
            raise AssertionError((marker, result))
        result += chunk
    return result


def visible_lines(output):
    plain = re.sub(rb"\x1b\[[0-?]*[ -/]*[@-~]", b"", output)
    return plain.replace(b"\r", b"").splitlines()


try:
    until(PROMPT)
    os.write(terminal, b"cat <(echo x\r")
    until(CONTINUATION)
    os.write(terminal, b")\r")
    out = until(PROMPT)
    assert b"x" in visible_lines(out), out
    os.write(terminal, b"cat <(echo y\r")
    until(CONTINUATION)
    os.write(terminal, b")\r")
    out = until(PROMPT)
    assert b"y" in visible_lines(out), out
    os.write(terminal, b"exit\r")
    deadline = time.monotonic() + 8
    while time.monotonic() < deadline:
        done, status = os.waitpid(pid, os.WNOHANG)
        if done:
            pid = 0
            assert os.waitstatus_to_exitcode(status) == 0, status
            break
        if select.select([terminal], [], [], 0.05)[0]:
            try:
                os.read(terminal, 4096)
            except OSError as error:
                if error.errno != errno.EIO:
                    raise
    else:
        raise AssertionError("the shell did not exit")
finally:
    if pid:
        os.kill(pid, signal.SIGKILL)
        os.waitpid(pid, 0)
    os.close(terminal)
