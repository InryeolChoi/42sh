"""Verify that an unfinished process substitution asks for more input."""

import errno
import os
import pty
import re
import select
import signal
import subprocess
import sys
import time


PROMPT = b"42sh$ "
CONTINUATION = b"> "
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


def children():
    """The states of the children of the shell; -A does not need a terminal."""
    listing = subprocess.run(["ps", "-A", "-o", "ppid=", "-o", "stat="],
                             stdout=subprocess.PIPE, check=True).stdout
    rows = [line.split() for line in listing.splitlines()]
    return [row[1] for row in rows if len(row) == 2 and int(row[0]) == pid]


def await_children(count, what):
    deadline = time.monotonic() + 4
    while len(children()) != count:
        assert time.monotonic() < deadline, (what, count, children())
        time.sleep(0.02)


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

    # A substitution that outlives its command is collected without any input.
    os.write(terminal, b"true <(sleep 1) <(sleep 1.2)\r")
    until(PROMPT)
    await_children(2, "running")
    await_children(0, "idle prompt")

    # Also while a line is edited or continued, and the line survives.
    os.write(terminal, b"true <(sleep 1)\r")
    until(PROMPT)
    os.write(terminal, b"echo keXt")
    until(b"keXt")
    await_children(1, "running")
    await_children(0, "partial line")
    os.write(terminal, b"\x1b[D\x7fp\r")
    out = until(PROMPT)
    assert b"kept" in visible_lines(out), out
    os.write(terminal, b"true <(sleep 1)\r")
    until(PROMPT)
    os.write(terminal, b"echo \\\r")
    until(CONTINUATION)
    await_children(1, "running")
    await_children(0, "continuation prompt")
    os.write(terminal, b"continued\r")
    out = until(PROMPT)
    assert b"continued" in visible_lines(out), out

    # Jobs that end next to it are still reported, with their own status.
    os.write(terminal, b"/bin/sh -c 'sleep 1; exit 7' & true <(sleep 1)\r")
    until(PROMPT)
    await_children(2, "running")
    await_children(0, "job and substitution")
    os.write(terminal, b"wait $!; echo status=$?\r")
    out = until(PROMPT)
    assert b"status=7" in visible_lines(out), out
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
