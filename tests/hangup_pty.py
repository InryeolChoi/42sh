import os
import signal
import tempfile
import time

from completion_session import Session

KEYS = {
    "empty line": b"",
    "typed text": b"abc",
    "reverse search": b"\x12",
    "reverse search with text": b"\x12end",
    "numeric argument": b"5\x1b5",
    "vi replacement": b"set -o vi\r\x1br",
    "second line": b"cat <<E\r\x12end",
}


def wait_for_exit(pid, seconds):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        ended, _ = os.waitpid(pid, os.WNOHANG)
        if ended:
            return True
        time.sleep(0.02)
    return False


def shell_ends_after_hangup(home, name, keys):
    session = Session(home)
    session.run("echo ready")
    os.write(session.tty, keys)
    time.sleep(0.2)
    os.close(session.tty)
    if not wait_for_exit(session.pid, 8):
        os.kill(session.pid, signal.SIGKILL)
        os.waitpid(session.pid, 0)
        raise AssertionError(name + ": the shell goes on without its terminal")


signal.signal(signal.SIGHUP, signal.SIG_IGN)
with tempfile.TemporaryDirectory() as home:
    for name, keys in KEYS.items():
        shell_ends_after_hangup(home, name, keys)
print("hangup PTY: all cases passed")
