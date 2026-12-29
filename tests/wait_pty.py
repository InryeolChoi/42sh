"""Interrupt and suspend wait in a terminal, and leave with stopped jobs."""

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
PASTE = re.compile(rb"\x1b\[\?2004[hl]")
binary = os.path.abspath(sys.argv[1])


class Session:
    def __init__(self):
        self.pid, self.tty = pty.fork()
        if self.pid == 0:
            os.environ.update(TERM="xterm", INPUTRC="/dev/null", HISTFILE="")
            signal.signal(signal.SIGINT, signal.SIG_DFL)
            os.execv(binary, [binary])
        self.pending = b""
        self.jobs = []
        self.until(PROMPT)

    def read(self, seconds):
        if not select.select([self.tty], [], [], max(seconds, 0))[0]:
            return False
        try:
            chunk = os.read(self.tty, 4096)
        except OSError as error:
            if error.errno != errno.EIO:
                raise
            return False
        self.pending = PASTE.sub(b"", self.pending + chunk)
        return bool(chunk)

    def until(self, marker, seconds=5):
        deadline = time.monotonic() + seconds
        while marker not in self.pending:
            if not self.read(deadline - time.monotonic()):
                raise AssertionError((marker, self.pending[-500:]))
        end = self.pending.index(marker) + len(marker)
        result, self.pending = self.pending[:end], self.pending[end:]
        return result

    def settle(self, seconds):
        """Keep reading: until its output is read, the shell may not go on."""
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            self.read(0.02)

    def run(self, line):
        """Run a line and return what it wrote before the next prompt."""
        os.write(self.tty, line + b"\r")
        self.until(b"\n")
        return self.until(PROMPT)

    def start(self, command):
        """Start a background job and return its process id."""
        self.run(command + b" &")
        pid = int(self.run(b'echo "pid=$!"').split(b"pid=")[1].split()[0])
        self.jobs.append(pid)
        # macOS can lose a stop signal that arrives during exec.
        deadline = time.monotonic() + 5
        while binary in subprocess.run(["ps", "-o", "args=", "-p", str(pid)],
                                       stdout=subprocess.PIPE, text=True).stdout:
            assert time.monotonic() < deadline, "the job did not start"
            time.sleep(0.005)
        return pid

    def wait_then(self, line, act):
        """Start waiting, act while the shell sleeps, and time the prompt."""
        os.write(self.tty, line + b"\r")
        self.until(b"\n")
        self.settle(0.3)
        assert PROMPT not in self.pending, self.pending
        act()
        began = time.monotonic()
        output = self.until(PROMPT, 3)
        return output, time.monotonic() - began

    def status(self):
        return int(self.run(b'echo "status=$?"').split(b"status=")[1].split()[0])

    def key(self, key):
        return lambda: os.write(self.tty, key)

    def ended(self, seconds=2):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            done, status = os.waitpid(self.pid, os.WNOHANG)
            if done:
                self.pid = 0
                return os.waitstatus_to_exitcode(status)
            self.read(0.02)
        return None

    def close(self):
        for job in self.jobs:
            for number in (signal.SIGKILL, signal.SIGCONT):
                try:
                    os.kill(job, number)
                except ProcessLookupError:
                    pass
        if self.pid:
            os.kill(self.pid, signal.SIGKILL)
            os.waitpid(self.pid, 0)
        os.close(self.tty)


def interrupt_stops_every_operand(shell):
    first = shell.start(b"sleep 30")
    second = shell.start(b"sleep 31")
    for line in (b"wait %1 %2", b"wait %d %d" % (first, second), b"wait"):
        output, _ = shell.wait_then(line, shell.key(b"\x03"))
        assert output.endswith(b"\r\n" + PROMPT), (line, output)
        assert shell.status() == 130, line
        listing = shell.run(b"jobs")
        assert listing.count(b"Running") == 2, (line, listing)


def suspend_returns_to_the_prompt(shell):
    first = shell.start(b"sleep 30")
    shell.start(b"sleep 31")
    for line in (b"wait %1", b"wait %1 %2", b"wait %d" % first, b"wait"):
        output, _ = shell.wait_then(line, shell.key(b"\x1a"))
        assert output.endswith(b"\r\n" + PROMPT), (line, output)
        assert shell.status() == 128 + signal.SIGTSTP, line
        listing = shell.run(b"jobs")
        assert listing.count(b"Running") == 2, (line, listing)
    # A foreground job still takes Ctrl-Z itself.
    os.write(shell.tty, b"sleep 32\r")
    shell.settle(0.3)
    os.write(shell.tty, b"\x1a")
    assert b"Stopped" in shell.until(PROMPT)


def stopped_target_ends_the_wait(shell):
    for form in (b"%%%d", b"$!", b""):
        pid = shell.start(b"sleep 30")
        number = 1
        line = b"wait " + (form % number if b"%" in form else form)
        output, _ = shell.wait_then(line, lambda: os.kill(pid, signal.SIGSTOP))
        expected = 128 + signal.SIGSTOP if form else 0
        assert shell.status() == expected, (line, output)
        listing = output + shell.run(b"jobs")
        assert b"[%d]" % number in listing and b"Stopped" in listing, listing
        assert shell.run(b"wait %%%d; echo again=$?" % number).count(
            b"again=%d" % (128 + signal.SIGSTOP)) == 1
        shell.run(b"bg %%%d" % number)
        listing = shell.run(b"jobs")
        assert b"Stopped" not in listing and b"Running" in listing, listing
        os.kill(pid, signal.SIGKILL)
        assert b"again=137" in shell.run(b"wait %%%d; echo again=$?" % number)


def stopped_operand_leaves_the_next(shell):
    pid = shell.start(b"sleep 30")
    shell.start(b"/bin/sh -c 'sleep 0.6; exit 7'")
    output, seconds = shell.wait_then(b"wait %1 %2",
        lambda: os.kill(pid, signal.SIGSTOP))
    assert shell.status() == 7 and seconds > 0.1, (output, seconds)


def child_status_is_no_interrupt(shell):
    shell.run(b"/bin/sh -c 'exit 130' & /bin/sh -c 'sleep 0.5; exit 9' &")
    shell.run(b"wait %1 %2")
    assert shell.status() == 9
    pid = shell.start(b"sleep 30")
    shell.run(b"/bin/sh -c 'sleep 0.7; exit 8' &")
    shell.wait_then(b"wait %d $!" % pid, lambda: os.kill(pid, signal.SIGINT))
    assert shell.status() == 8


def other_commands_renew_the_warning(shell):
    shell.start(b"sleep 30")
    os.kill(shell.jobs[0], signal.SIGSTOP)
    shell.settle(0.1)
    shell.run(b"jobs")
    for between in (b"A=1", b"A=1 B=2", b">/dev/null", b"(:)", b"echo x | cat",
                    b"echo x", b"A=1 echo x", b"sleep 0 &"):
        assert b"stopped jobs" in shell.run(b"exit 3"), between
        shell.run(between)
    assert b"stopped jobs" in shell.run(b"exit 3")
    os.write(shell.tty, b"exit 3\r")
    assert shell.ended() == 3


def inherited_sigchld_mask_allows_wait():
    def block_sigchld():
        signal.pthread_sigmask(signal.SIG_BLOCK, {signal.SIGCHLD})

    result = subprocess.run(
        [binary, "-c", '/bin/sleep 0.25 & wait "$!"; echo "resumed:$?"'],
        preexec_fn=block_sigchld, capture_output=True, timeout=6, check=True,
    )
    assert result.stdout == b"resumed:0\n" and not result.stderr, result


inherited_sigchld_mask_allows_wait()

for case in (interrupt_stops_every_operand, suspend_returns_to_the_prompt,
             stopped_target_ends_the_wait, stopped_operand_leaves_the_next,
             child_status_is_no_interrupt, other_commands_renew_the_warning):
    session = Session()
    try:
        case(session)
    except AssertionError:
        print("wait_pty:", case.__name__, file=sys.stderr)
        raise
    finally:
        session.close()
