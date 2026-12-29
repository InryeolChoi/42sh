"""Verify that finished jobs are reaped while the prompt waits for input."""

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
binary = os.path.abspath(sys.argv[1])
shell, tty = pty.fork()
if shell == 0:
    os.environ.update(TERM="xterm", INPUTRC="/dev/null", HISTFILE="")
    # Background jobs of a script inherit it ignored, and so would our jobs.
    signal.signal(signal.SIGINT, signal.SIG_DFL)
    os.execv(binary, [binary])

pending = b""


def receive(seconds):
    """Collect output for at most this long. False if there was none."""
    global pending
    if not select.select([tty], [], [], max(seconds, 0))[0]:
        return False
    try:
        chunk = os.read(tty, 4096)
    except OSError as error:
        if error.errno != errno.EIO:
            raise
        chunk = b""
    pending += chunk
    return bool(chunk)


def read_until(marker, seconds=8):
    global pending
    deadline = time.monotonic() + seconds
    while marker not in pending:
        if not receive(deadline - time.monotonic()):
            raise AssertionError((marker, pending[-500:]))
    length = pending.index(marker) + len(marker)
    result, pending = pending[:length], pending[length:]
    return result


def run(line):
    os.write(tty, line + b"\r")
    return read_until(PROMPT)


def start(line):
    """Start a background job. Returns its first pid and the output."""
    output = run(line)
    found = re.search(rb"\[\d+\] (\d+)\r\n", output)
    assert found, output
    return int(found.group(1)), output


def exists(pid):
    """A zombie still exists; a reaped process does not."""
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    return True


def await_condition(holds, what, seconds=8):
    deadline = time.monotonic() + seconds
    while not holds():
        assert time.monotonic() < deadline, what
        time.sleep(0.02)


def process_state(pid, column):
    result = subprocess.run(["ps", "-o", column + "=", "-p", str(pid)],
                            stdout=subprocess.PIPE, check=False)
    return result.stdout.strip()


def await_reaped(pid, what):
    await_condition(lambda: not exists(pid), what + ": still a zombie", 4)


try:
    read_until(PROMPT)

    # No input at all. The report still waits for the next prompt.
    job, _ = start(b"/bin/sleep 0.12 &")
    await_reaped(job, "idle prompt")
    assert not receive(0.2), pending
    output = run(b"")
    assert output.count(b"Done") == 1, output

    # The job may be over before the prompt appears.
    job, _ = start(b"/usr/bin/true &")
    await_reaped(job, "immediate exit")
    run(b"")

    # A line being edited survives.
    job, _ = start(b"/bin/sleep 0.3 | /bin/sleep 0.3 &")
    os.write(tty, b"printf '<%s>\\n' keXt")
    read_until(b"keXt")
    await_reaped(job, "partial line")
    os.write(tty, b"\x1b[D\x7fp\r")
    output = read_until(PROMPT)
    assert b"<kept>\r\n" in output, output

    # So does a continued command.
    job, _ = start(b"/bin/sleep 0.3 &")
    os.write(tty, b"printf '<%s>\\n' \\\r")
    read_until(b"> ")
    await_reaped(job, "continuation prompt")
    assert b"<continued>\r\n" in run(b"continued")

    # Interrupts work before and after a job is reaped.
    job, _ = start(b"/bin/sleep 0.3 &")
    for _ in range(2):
        os.write(tty, b"unwanted")
        read_until(b"unwanted")
        os.write(tty, b"\x03")
        read_until(PROMPT)
        await_reaped(job, "after an interrupt")
    assert b"status=130\r\n" in run(b"printf 'status=%s\\n' ${?}")

    # Nor is one lost that arrives while the shell is reaping.
    jobs = [start(b"/bin/sleep 60 &")[0] for _ in range(20)]
    for delay in range(200):
        os.kill(shell, signal.SIGCHLD)
        resume = time.perf_counter() + delay % 50 * 1e-6
        while time.perf_counter() < resume:
            pass
        os.kill(shell, signal.SIGINT)
        read_until(PROMPT)
    for job in jobs:
        os.kill(job, signal.SIGTERM)
        await_reaped(job, "terminated job")
    run(b"")

    # A foreground job keeps its status and the terminal meanwhile.
    job, _ = start(b"/bin/sleep 0.1 &")
    os.write(tty, b"/bin/sh -c 'echo rea\"\"dy; read line; sleep 0.3;"
             b" test $line = typed && exit 7'\r")
    read_until(b"ready\r\n")
    run(b"typed")
    output = run(b"printf 'status=%s\\n' ${?}")
    assert b"status=7\r\n" in output, output
    await_reaped(job, "foreground wait")

    # Stops and continues are noticed too, and the job can be brought back.
    job, _ = start(b"/bin/sleep 20 &")
    # A stop sent between fork and exec can get lost.
    await_condition(lambda: b"sleep" in process_state(job, "comm"), "exec")
    os.kill(job, signal.SIGSTOP)
    await_condition(lambda: process_state(job, "stat").startswith(b"T"), "stop")
    output = run(b"jobs")
    assert b"Stopped (SIGSTOP)" in output, output
    os.write(tty, b"fg\r")
    read_until(b"fg\r\n")
    read_until(b"/bin/sleep 20 &")
    # Until the job has the terminal, the interrupt would go to the shell.
    await_condition(lambda: os.tcgetpgrp(tty) == job, "foreground")
    os.write(tty, b"\x03")
    read_until(PROMPT)
    assert b"status=130\r\n" in run(b"printf 'status=%s\\n' ${?}")
    assert not exists(job)

    os.write(tty, b"exit 0\r")
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        done, status = os.waitpid(shell, os.WNOHANG)
        if done:
            shell = 0
            assert os.waitstatus_to_exitcode(status) == 0, status
            break
        receive(0.05)
    else:
        raise AssertionError("exit did not terminate the shell")
finally:
    if shell:
        os.kill(shell, signal.SIGKILL)
        os.waitpid(shell, 0)
    os.close(tty)
