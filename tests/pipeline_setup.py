"""Check that a pipeline that cannot be set up leaves no memory behind."""

import os
import shutil
import subprocess
import sys


script = "ulimit -S -n 5; echo a | cat & wait"

result = subprocess.run(
    [sys.argv[1], "-c", script],
    env={**os.environ, "LC_ALL": "C"},
    capture_output=True,
    timeout=30,
)
assert b"42sh: pipeline setup" in result.stderr, result.stderr

valgrind = shutil.which("valgrind")
if valgrind:
    checked = subprocess.run(
        [valgrind, "--leak-check=full", "--show-leak-kinds=definite", "--trace-children=yes",
         sys.argv[1], "-c", script],
        env={**os.environ, "LC_ALL": "C"},
        capture_output=True,
        timeout=60,
    )
    assert b"42sh: pipeline setup" in checked.stderr, checked.stderr
    for line in checked.stderr.splitlines():
        if b"definitely lost:" in line:
            assert b"0 bytes in 0 blocks" in line, line
