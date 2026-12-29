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
CHILD = "/bin/cat <&4 > /dev/null 2>&1 &"
# Gives the shell a pipe as descriptor 4. The redirections of sh need not
# accept a number above 9 for that.
LAUNCHER = """import os, sys
gate = int(sys.argv[1])
os.dup2(gate, 4)
os.close(gate)
os.execv(sys.argv[2], sys.argv[2:])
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
):
    reader, release = os.pipe()
    # Not 4, which the launcher replaces.
    gate = fcntl.fcntl(reader, fcntl.F_DUPFD, 20)
    os.close(reader)
    errors, stderr = os.pipe()
    # The child runs until this test closes its end of the gate.
    shell = subprocess.Popen(
        [sys.executable, "-c", LAUNCHER, str(gate),
         os.path.abspath(sys.argv[1]), "-c", script],
        env={**os.environ, "LC_ALL": "C"},
        pass_fds=(gate,),
        stdin=subprocess.DEVNULL,
        stdout=subprocess.DEVNULL,
        stderr=stderr,
    )
    os.close(gate)
    os.close(stderr)
    try:
        line = read_line(errors, 5)
        assert line == b"EOF\n", (script, line)
        assert shell.wait(timeout=5) == 0, (script, shell.returncode)
        # Only the child can still have the other end. Without one, this fails.
        os.write(release, b"x")
    finally:
        os.close(release)
        shell.wait(timeout=30)
        os.close(errors)
