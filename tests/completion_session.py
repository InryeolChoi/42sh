"""A shell at a terminal whose completion is tested."""

import errno
import os
import pty
import re
import select
import signal
import sys
import time


PROMPT = b"42sh$ "
SEQUENCE = re.compile(rb"\x1b\[\?2004[hl]\r?|\x07")
shell = os.path.abspath(sys.argv[1])
LOCALE = "en_US.UTF-8" if sys.platform == "darwin" else "C.UTF-8"


class Session:
    def __init__(self, home, inputrc="/dev/null", term="dumb", extra=None):
        self.pid, self.tty = pty.fork()
        if self.pid == 0:
            os.chdir(home)
            os.execve(shell, [shell], {
                "HOME": home, "PWD": home, "PATH": home + "/bin", "HISTFILE": "",
                "INPUTRC": inputrc, "TERM": term, "LC_ALL": LOCALE,
                "COLUMNS": "200", "LINES": "100", "ZED_ONE": "one", "ZEBRA": "stripes",
                **(extra or {}),
            })
        self.pending = b""
        self.until(re.escape(PROMPT))

    def until(self, pattern, seconds=8):
        deadline = time.monotonic() + seconds
        while True:
            self.pending = SEQUENCE.sub(b"", self.pending)
            found = re.search(pattern, self.pending)
            if found:
                result = self.pending[:found.end()]
                self.pending = self.pending[found.end():]
                return result
            left = deadline - time.monotonic()
            if left <= 0 or not select.select([self.tty], [], [], left)[0]:
                raise AssertionError((pattern, self.pending))
            try:
                chunk = os.read(self.tty, 4096)
            except OSError as error:
                if error.errno != errno.EIO:
                    raise
                chunk = b""
            if not chunk:
                raise AssertionError((pattern, self.pending, "closed"))
            self.pending += chunk

    def run(self, keys):
        """Type keys and Enter. Returns the output up to the next prompt."""
        os.write(self.tty, keys.encode() + b"\recho end$((1+1))\r")
        return self.until(rb"\nend2\r\n[^\n]*" + re.escape(PROMPT)).decode()

    def listing(self, keys):
        """The candidates that a second Tab shows. The line is dropped."""
        os.write(self.tty, keys.encode() + b"\t\t")
        output = self.until(rb"\n[^\n]*\r?\n(?:[^\n]*\n)*?[^\n]*" + re.escape(PROMPT))
        os.write(self.tty, b"\x01\x0b\r")
        self.until(rb"\n[^\n]*" + re.escape(PROMPT))
        lines = output.decode().split("\r\n")[1:-1]
        return " ".join(lines).split()

    def close(self):
        os.kill(self.pid, signal.SIGKILL)
        # On macOS it only ends once nobody can read its output any more.
        os.close(self.tty)
        os.waitpid(self.pid, 0)


def write(path, text="", mode=0o644):
    with open(path, "w", encoding="utf-8") as file:
        file.write(text)
    os.chmod(path, mode)
