import os
import pty
import select
import signal
import sys
import time


PROMPT = b"42sh$ "
command = [os.path.abspath(sys.argv[1])] + sys.argv[2:]
pid, tty = pty.fork()
if pid == 0:
    os.environ.update(TERM="dumb", INPUTRC="/dev/null", HISTFILE="", LC_ALL="C", PS1="42sh$ ")
    signal.signal(signal.SIGINT, signal.SIG_DFL)
    os.execv(command[0], command)

pending = b""


def read_until(marker, seconds=10):
    global pending
    deadline = time.monotonic() + seconds
    while marker not in pending:
        remaining = deadline - time.monotonic()
        if remaining <= 0 or not select.select([tty], [], [], remaining)[0]:
            raise AssertionError((marker, pending[-500:]))
        pending += os.read(tty, 4096)
    length = pending.index(marker) + len(marker)
    result, pending = pending[:length], pending[length:]
    return result


def run(line):
    os.write(tty, line + b"\r")
    return read_until(PROMPT)


def wait_for_state(state):
    deadline = time.monotonic() + 10
    while True:
        listing = run(b"jobs")
        if state in listing:
            return
        assert time.monotonic() < deadline, (state, listing)
        time.sleep(0.05)


def background_readers_stop():
    for line in (b"cat &", b"read x &", b"sh -c 'read x' &", b"{ cat; } &", b"cat | cat &"):
        run(line)
        wait_for_state(b"Stopped")
        run(b"kill -9 %%; wait")
    assert b"terminal=0" in run(b"[ -t 0 ] & wait $!; echo terminal=$?")


def normal_exit_keeps_settings():
    run(b"stty tostop -ixon")
    settings = run(b"stty -a").split()
    assert b"tostop" in settings and b"-tostop" not in settings, settings
    assert b"-ixon" in settings, settings
    run(b"/bin/echo late &")
    wait_for_state(b"Stopped")
    run(b"kill -9 %%; wait")
    run(b"sh -c 'stty -tostop ixon; exit 3'")
    settings = run(b"stty -a").split()
    assert b"-tostop" in settings and b"ixon" in settings, settings


def signal_and_stop_restore_settings():
    run(b"sh -c 'stty -ixon; kill -9 $$'")
    settings = run(b"stty -a").split()
    assert b"ixon" in settings, settings
    run(b"sh -c 'stty -ixon; kill -STOP $$; stty -a >&2'")
    settings = run(b"stty -a").split()
    assert b"ixon" in settings, settings
    resumed = run(b"fg").split()
    assert b"-ixon" in resumed, resumed


try:
    read_until(PROMPT)
    background_readers_stop()
    normal_exit_keeps_settings()
    signal_and_stop_restore_settings()
    os.write(tty, b"exit\r")
    deadline = time.monotonic() + 10
    while os.waitpid(pid, os.WNOHANG)[0] == 0:
        assert time.monotonic() < deadline, "the shell did not exit"
        if select.select([tty], [], [], 0.05)[0]:
            try:
                os.read(tty, 4096)
            except OSError:
                pass
    pid = 0
finally:
    if pid:
        os.kill(pid, signal.SIGKILL)
        os.waitpid(pid, 0)
    os.close(tty)
