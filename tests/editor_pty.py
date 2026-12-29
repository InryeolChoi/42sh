"""Verify basic cursor editing and prompt interrupt via a real PTY."""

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
    os.environ.update(TERM="xterm", INPUTRC="/dev/null", HISTFILE="")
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
    os.write(terminal, b"printf '%s\\n' abXc\x1b[D\x7f\r")
    out = until(PROMPT)
    assert b"abc" in visible_lines(out), out
    os.write(terminal, b"printf unwanted")
    until(b"printf unwanted")
    os.write(terminal, b"\x03")
    until(PROMPT)
    os.write(terminal, b"printf '%s\\n' recovered\r")
    out = until(PROMPT)
    assert b"recovered" in visible_lines(out), out
    os.write(terminal, b"\x04")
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
        raise AssertionError("EOF did not exit")
finally:
    if pid:
        os.kill(pid, signal.SIGKILL)
        os.waitpid(pid, 0)
    os.close(terminal)
