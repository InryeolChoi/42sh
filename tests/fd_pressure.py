"""Check that repeated pipelines run with a low process descriptor limit."""

import os
import resource
import subprocess
import sys


def restrict_fds():
    _, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
    low = 32 if hard == resource.RLIM_INFINITY else min(32, hard)
    resource.setrlimit(resource.RLIMIT_NOFILE, (low, hard))


command = "printf x | cat; " * 128 + 'printf "%s" done'
result = subprocess.run(
    [sys.argv[1], "-c", command],
    env={**os.environ, "LC_ALL": "C"},
    preexec_fn=restrict_fds,
    capture_output=True,
    timeout=30,
    check=True,
)
assert result.stdout == b"x" * 128 + b"done", result.stdout
assert not result.stderr, result.stderr
