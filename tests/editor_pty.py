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
    """Read at least once, up to the marker."""
    result = b""
    deadline = time.monotonic() + 8
    while not result or marker not in result:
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


def until_line(line):
    """Read up to the prompt after this line. A redrawn prompt has no newline."""
    result = b""
    pattern = re.compile(line + rb"\r*\n[^\n]*" + re.escape(PROMPT))
    while not pattern.search(result):
        result += until(b"")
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
    # An interrupt right behind other keys gives a new prompt, and the next line
    # is whole: neither lost nor taken for the rest of a search or a paste.
    for number, keys in enumerate((
        b"z\x7f\x03", b"echo no\x03", b"\x12e\x03", b"\x1b\x03", b"\x1b[200~no\x03",
    ) * 8):
        for key in keys:
            os.write(terminal, bytes([key]))
        until_line(b"")
        os.write(terminal, b"echo kept%d\r" % number)
        until_line(b"\n[^\n]*kept%d" % number)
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
