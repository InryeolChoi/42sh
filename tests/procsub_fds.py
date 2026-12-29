"""Check that process substitutions keep no descriptors and no children."""

import os
import resource
import subprocess
import sys
import time


def restrict_fds():
    _, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
    low = 64 if hard == resource.RLIM_INFINITY else min(64, hard)
    resource.setrlimit(resource.RLIMIT_NOFILE, (low, hard))


def children(pid):
    """The states of the children of a process, as ps reports them."""
    listing = subprocess.run(
        ["ps", "-o", "ppid=,stat="], capture_output=True, text=True, check=True
    )
    states = []
    for line in listing.stdout.splitlines():
        fields = line.split()
        if len(fields) == 2 and int(fields[0]) == pid:
            states.append(fields[1])
    return states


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

# A substitution that outlives its command leaves no zombie behind.
shell = subprocess.Popen(
    [sys.argv[1], "-c", "cat <(echo x) > /dev/null; sleep 2"],
    env={**os.environ, "LC_ALL": "C"},
    stdout=subprocess.DEVNULL,
    stderr=subprocess.DEVNULL,
)
try:
    time.sleep(1)
    states = children(shell.pid)
    assert not [state for state in states if state.startswith("Z")], states
finally:
    shell.wait(timeout=30)
assert shell.returncode == 0, shell.returncode
