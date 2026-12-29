"""Check that process substitutions keep no descriptors and no children."""

import fcntl
import os
import resource
import select
import subprocess
import sys
import time


def restrict_fds():
    _, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
    low = 64 if hard == resource.RLIM_INFINITY else min(64, hard)
    resource.setrlimit(resource.RLIMIT_NOFILE, (low, hard))


def children(pid):
    """The state and name of each child of a process, as ps reports them.

    -A lists every process. Without it ps selects those of its own terminal,
    of which there may be none, as in CI.
    """
    listing = subprocess.run(
        ["ps", "-A", "-o", "ppid=", "-o", "stat=", "-o", "comm="],
        capture_output=True, text=True, check=True,
    )
    found = []
    for line in listing.stdout.splitlines():
        fields = line.split(None, 2)
        if len(fields) >= 2 and int(fields[0]) == pid:
            found.append((fields[1], fields[2] if len(fields) > 2 else ""))
    return found


command = "cat <(echo x) > /dev/null; " * 1000 + 'printf "%s" done'
result = subprocess.run(
    [sys.argv[1], "-c", command],
    env={**os.environ, "LC_ALL": "C"},
    preexec_fn=restrict_fds,
    capture_output=True,
    timeout=120,
    check=True,
)
assert result.stdout == b"done", result.stdout
assert not result.stderr, result.stderr

# A command that fails must leave its descriptors behind as well.
failing = "cat <(echo x) /nonexistent > /dev/null 2>&1; " * 1000 + 'printf "%s" done'
result = subprocess.run(
    [sys.argv[1], "-c", failing],
    env={**os.environ, "LC_ALL": "C"},
    preexec_fn=restrict_fds,
    capture_output=True,
    timeout=120,
    check=True,
)
assert result.stdout == b"done", result.stdout
assert not result.stderr, result.stderr

# A substitution that outlives its command leaves no zombie behind, whether the
# shell then runs a command, waits, or reads its input.
for script, sleeps_in in (
    ("true <(sleep 0.3); sleep 3; true", "command"),
    ("true <(sleep 0.3); sleep 3 & wait; true", "wait"),
    ("true <(sleep 0.3)\nsleep 3 &\n", "input"),
):
    shell = subprocess.Popen(
        [sys.argv[1]] + ([] if sleeps_in == "input" else ["-c", script]),
        env={**os.environ, "LC_ALL": "C"},
        stdin=subprocess.PIPE,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    try:
        if sleeps_in == "input":
            shell.stdin.write(script.encode())
            shell.stdin.flush()
        # While the substitution runs there must be two children, or this test
        # would not notice a zombie either.
        deadline = time.monotonic() + 5
        seen = 0
        while seen < 2 and time.monotonic() < deadline:
            seen = max(seen, len(children(shell.pid)))
        assert seen == 2, (sleeps_in, seen)
        time.sleep(0.8)
        left = children(shell.pid)
        assert len(left) == 1 and not left[0][0].startswith("Z"), (sleeps_in, left)
    finally:
        shell.stdin.close()
        shell.wait(timeout=30)
    assert shell.returncode == 0, (sleeps_in, shell.returncode)

# A child started by a command substitution does not hold the pipe of another
# one: the consumer sees the end of its file while that child still runs.
CONSUMER = ">(cat > /dev/null; echo EOF >&2)"
# The child tells its pid on descriptor 5 and waits for the end of descriptor 4.
CHILD = (
    "/bin/sh -c 'echo READY $$ >&5; read x <&4; echo RELEASED $$ >&5'"
    " > /dev/null 2>&1 &"
)
# Gives the shell pipes as descriptors 4 and 5. The redirections of sh need not
# accept a number above 9 for that.
LAUNCHER = """import os, sys
for source, target in ((int(sys.argv[1]), 4), (int(sys.argv[2]), 5)):
    os.dup2(source, target)
    os.close(source)
os.execv(sys.argv[3], sys.argv[3:])
"""


def read_line(fd, seconds):
    """Read up to a newline, which may take several reads, or as far as it goes."""
    deadline = time.monotonic() + seconds
    line = b""
    while not line.endswith(b"\n"):
        remaining = max(deadline - time.monotonic(), 0)
        if not select.select([fd], [], [], remaining)[0]:
            break
        chunk = os.read(fd, 100)
        if not chunk:
            break
        line += chunk
    return line


def pipe_above(number):
    """A pipe whose ends the launcher does not replace."""
    ends = []
    for end in os.pipe():
        ends.append(fcntl.fcntl(end, fcntl.F_DUPFD_CLOEXEC, number))
        os.close(end)
    return ends


def alive(pid):
    state = subprocess.run(["ps", "-o", "stat=", "-p", str(pid)],
                           stdout=subprocess.PIPE, check=False).stdout.strip()
    return bool(state) and not state.startswith(b"Z")


def check_end_of_file(script, seconds=5):
    """The consumer of the script gets EOF while the child of it still waits."""
    gate, release = pipe_above(20)
    status, status_writer = pipe_above(20)
    errors, stderr = pipe_above(20)
    shell = subprocess.Popen(
        [sys.executable, "-c", LAUNCHER, str(gate), str(status_writer),
         os.path.abspath(sys.argv[1]), "-c", script],
        env={**os.environ, "LC_ALL": "C"},
        pass_fds=(gate, status_writer),
        stdin=subprocess.DEVNULL,
        stdout=subprocess.DEVNULL,
        stderr=stderr,
    )
    for fd in (gate, status_writer, stderr):
        os.close(fd)
    try:
        word, _, number = read_line(status, seconds).partition(b" ")
        assert word == b"READY", ("no child", script, word)
        child = int(number)
        assert child != shell.pid, script
        line = read_line(errors, seconds)
        assert line == b"EOF\n", ("no end of file", script, line)
        assert shell.wait(timeout=seconds) == 0, (script, shell.returncode)
        assert alive(child), ("the child is gone", script)
        assert not select.select([status], [], [], 0.05)[0], ("released", script)
        os.close(release)
        release = -1
        line = read_line(status, seconds)
        assert line == b"RELEASED %d\n" % child, ("not released", script, line)
        deadline = time.monotonic() + seconds
        while alive(child):
            assert time.monotonic() < deadline, ("the child stays", script)
            time.sleep(0.02)
    finally:
        if release >= 0:
            os.close(release)
        shell.wait(timeout=30)
        os.close(status)
        os.close(errors)


for script in (
    f'echo {CONSUMER} "$({CHILD})"',
    f"/bin/echo {CONSUMER} `{CHILD}`",
    f"echo {CONSUMER} $(echo $({CHILD}))",
    f"echo {CONSUMER} $(cat <({CHILD}))",
    f"echo x > {CONSUMER} 3> $({CHILD} echo /dev/null)",
    f"cat <(echo {CONSUMER} $({CHILD}))",
    f"p=<(true); echo {CONSUMER} $({CHILD})",
    # The source has the name of the variable, but does not refer to it.
    f"p={CONSUMER} v=$(printf %s p >/dev/null; {CHILD})",
    f"p={CONSUMER} v=$(echo '$p' \\$p \"\\$p\" export p >/dev/null; {CHILD})",
    f"p={CONSUMER} v=$(# use $p\n{CHILD})",
    f"p={CONSUMER} v=$(p=3; unset p; {CHILD})",
    f"p={CONSUMER} v=$(echo $(echo '$p' p) $pp >/dev/null; {CHILD})",
    # A redirection before the command does not make its name a reference.
    f"p={CONSUMER} v=$(7>/dev/null printf %s export p >/dev/null; {CHILD})",
):
    check_end_of_file(script)

# The check itself must fail without the child, whoever else has the pipes.
# It may still be ending when the test looks, but then it reports no release.
ENDED = ("the child is gone", "not released")
HOLDER = ">(cat > /dev/null; echo EOF >&2; /bin/cat <&4 > /dev/null)"
for reasons, script in (
    (("no child",), f"echo {CONSUMER} $(true)"),
    (("no child",), f"echo {HOLDER} $(true)"),
    (ENDED, f"echo {HOLDER} $(/bin/sh -c 'echo READY $$ >&5' > /dev/null 2>&1 &)"),
    (ENDED, f"echo {HOLDER} $(/bin/sh -c 'echo READY $$ >&5; read x' &)"),
):
    try:
        check_end_of_file(script, 5 if reasons is ENDED else 1)
    except AssertionError as error:
        assert error.args[0][0] in reasons, (reasons, script, error)
    else:
        raise AssertionError(("the check does not notice", script))
