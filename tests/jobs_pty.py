"""Drive a foreground pipeline through terminal stop, bg, fg and interrupt."""

import errno
import os
import pty
import select
import signal
import sys
import time


PROMPT = b"42sh$ "
binary = os.path.abspath(sys.argv[1])
pid, tty = pty.fork()
if pid == 0:
    os.environ.update(TERM="xterm", INPUTRC="/dev/null", HISTFILE="")
    signal.signal(signal.SIGINT, signal.SIG_DFL)
    os.execv(binary, [binary])

pending = b""


def read_until(marker, seconds=10):
    global pending
    deadline = time.monotonic() + seconds
    while marker not in pending:
        remaining = deadline - time.monotonic()
        if remaining <= 0 or not select.select([tty], [], [], remaining)[0]:
            raise AssertionError((marker, pending[-500:]))
        chunk = os.read(tty, 4096)
        if not chunk:
            raise AssertionError((marker, pending[-500:]))
        pending += chunk
    length = pending.index(marker) + len(marker)
    result, pending = pending[:length], pending[length:]
    return result


def send(line):
    os.write(tty, line)


try:
    read_until(PROMPT)
    send(b"/bin/sh -c 'echo start; sleep 20' | cat\r")
    read_until(b"start\r\n")
    send(b"\x1a")
    stopped = read_until(PROMPT)
    assert b"Stopped" in stopped, stopped
    send(b"jobs -l\r")
    listing = read_until(PROMPT)
    assert b"Stopped" in listing and b"sleep 20" in listing, listing
    send(b"bg\r")
    resumed = read_until(PROMPT)
    assert b"[1]" in resumed, resumed
    assert b"| cat\r\n" in resumed, resumed
    send(b"fg\r")
    read_until(b"sleep 20' | cat\r\n")
    time.sleep(0.15)
    send(b"\x03")
    read_until(PROMPT)
    send(b"printf 'status=%s\\n' ${?}\r")
    interrupted = read_until(PROMPT)
    assert b"status=130\r\n" in interrupted, interrupted
    send(b"sleep 40 & sleep 41 &\r")
    listing = read_until(PROMPT)
    assert b"sleep 40 &" in listing and b"sleep 41 &" in listing, listing
    send(b"jobs\r")
    listing = read_until(PROMPT)
    assert b"sleep 40 &" in listing and b"sleep 41 &" in listing, listing
    send(b"kill %2 %3\r")
    read_until(PROMPT)
    send(b"sleep 50 & sleep 51 &\r")
    listing = read_until(PROMPT)
    assert b"sleep 50 &" in listing and b"sleep 51 &" in listing, listing
    send(b"kill %4 %5\r")
    read_until(PROMPT)
    send(b"{ sleep 5; echo y; } &\r")
    listing = read_until(PROMPT)
    assert b"{ sleep 5; echo y; } &" in listing, listing
    send(b"jobs\r")
    listing = read_until(PROMPT)
    assert b"{ sleep 5; echo y; } &" in listing, listing
    send(b"kill %6\r")
    read_until(PROMPT)
    send(b"sleep 60 &\r")
    read_until(PROMPT)
    send(b"wait\r")
    time.sleep(0.15)
    send(b"\x03")
    interrupted = read_until(PROMPT)
    assert b"\r\n" in interrupted, interrupted
    send(b"kill %7\r")
    read_until(PROMPT)
    send(b"sleep 80 & sleep 81 &\r")
    read_until(PROMPT)
    send(b"kill %8 %9\r")
    read_until(PROMPT)
    send(b"exit 0\r")
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        done, status = os.waitpid(pid, os.WNOHANG)
        if done:
            pid = 0
            assert os.waitstatus_to_exitcode(status) == 0, status
            break
        if select.select([tty], [], [], 0.05)[0]:
            try:
                os.read(tty, 4096)
            except OSError as error:
                if error.errno != errno.EIO:
                    raise
    else:
        raise AssertionError("exit did not terminate the shell")
finally:
    if pid:
        os.kill(pid, signal.SIGKILL)
        os.waitpid(pid, 0)
    os.close(tty)
