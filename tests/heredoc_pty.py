"""Verify tab-stripping here-documents through the interactive PTY path."""

import errno
import os
import pty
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


try:
    until(PROMPT)
    os.write(terminal, b"cat <<-END\r")
    until(b"> ")
    os.write(terminal, b"\tstripped\r")
    until(b"> ")
    os.write(terminal, b"\tEND\r")
    out = until(PROMPT)
    assert b"stripped" in out, out
    assert b"\tstripped" not in out, out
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
