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


def until_prompt(marker):
    """Read up to the marker and the next prompt, which can come together."""
    result = until(marker)
    if PROMPT not in result[result.rindex(marker):]:
        result += until(PROMPT)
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

    # Everything at once, as when it is pasted. What follows is a command again.
    os.write(terminal, b"cat <<-END\r\tahead$((1+1))\r\tEND\recho next$((1+1))\r")
    out = until_prompt(b"next2\r\n")
    assert b"ahead2\r\n" in out, out
    # An interrupt drops the command.
    os.write(terminal, b"cat <<END\rtext\r")
    until(b"> text\r\n")
    time.sleep(0.2)
    os.write(terminal, b"\x03")
    until(PROMPT)
    os.write(terminal, b"echo status$?\r")
    until_prompt(b"status130\r\n")
    # So does the end of the input, but the shell goes on.
    os.write(terminal, b"cat <<END\rtext\r\x04")
    until_prompt(b"unexpected end of here-document")
    os.write(terminal, b"echo status$?\r")
    until_prompt(b"status2\r\n")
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
