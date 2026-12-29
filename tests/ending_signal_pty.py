import os
import pty
import re
import select
import signal
import sys
import time


command = ["/usr/bin/env", "PS1=42sh$ ", "PS2=more ", os.path.abspath(sys.argv[1])] + sys.argv[2:]
PROMPT = b"42sh$ "
SHOW = 'echo "settings $(stty -a) end."'
AROUND = SHOW + '; "$@"; echo "status=$?."; ' + SHOW + '; echo finished'


def read_until(tty, marker, seconds=10):
    output = b""
    deadline = time.monotonic() + seconds
    while marker not in output:
        remaining = deadline - time.monotonic()
        if remaining <= 0 or not select.select([tty], [], [], remaining)[0]:
            raise AssertionError((marker, output[-500:]))
        output += os.read(tty, 4096)
    return output


def settings_in(output):
    settings = re.search(rb"settings (.*?) end\.", output, re.S).group(1)
    return re.sub(rb"-?pendin\b", b"", settings).split()


def end_shell_while_editing(number, keys, expected, term="xterm"):
    pid, tty = pty.fork()
    if pid == 0:
        os.environ.update(TERM=term, INPUTRC="/dev/null", HISTFILE="", LC_ALL="C")
        os.execv("/bin/sh", ["sh", "-c", AROUND, "sh"] + command)
    shell = 0
    try:
        before = settings_in(read_until(tty, PROMPT))
        os.write(tty, b"echo pid=$$.\r")
        shell = int(re.search(rb"pid=(\d+)\.", read_until(tty, PROMPT)).group(1))
        os.write(tty, keys)
        editing = read_until(tty, expected)
        os.kill(shell, number)
        ending = read_until(tty, b"finished")
        shell = 0
        assert b"status=%d." % (128 + number) in ending, (number, ending)
        assert settings_in(ending) == before, (number, keys, before, ending)
        if term == "xterm":
            assert b"\x1b[?2004l" in ending, ending
        else:
            assert b"2004" not in editing + ending, editing + ending
    finally:
        if shell:
            os.kill(shell, signal.SIGKILL)
        os.close(tty)
        os.waitpid(pid, 0)


for number in (signal.SIGHUP, signal.SIGUSR1, signal.SIGUSR2, signal.SIGALRM):
    end_shell_while_editing(number, b"abc", b"abc")
end_shell_while_editing(signal.SIGHUP, b"\x12", b"i-search")
end_shell_while_editing(signal.SIGHUP, b"echo 'a\r", b"more ")
end_shell_while_editing(signal.SIGHUP, b"set -o vi\rabc", b"abc")
end_shell_while_editing(signal.SIGUSR1, b"trap 'echo no' USR1; trap - USR1\rabc", b"$ abc")
end_shell_while_editing(signal.SIGUSR1, b"abc", b"abc", "dumb")
