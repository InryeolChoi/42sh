"""Check history expansion, recall and fc in a terminal.

HOME and HISTFILE are always in a temporary directory, never the user's own.
"""

import errno
import os
import pty
import re
import select
import signal
import stat
import subprocess
import sys
import tempfile
import time

PROMPT = b"42sh$ "
CONTINUATION = b"> "
PASTE = re.compile(rb"\x1b\[\?2004[hl]")
binary = os.path.abspath(sys.argv[1])
home = tempfile.TemporaryDirectory(prefix="42sh-history.")
KEPT = ("PATH", "TMPDIR", "LANG", "LC_ALL", "ASAN_OPTIONS", "UBSAN_OPTIONS")


def path(name):
    return os.path.join(home.name, name)


def environment(histfile, **more):
    kept = {name: os.environ[name] for name in KEPT if name in os.environ}
    return {**kept, "HOME": home.name, "HISTFILE": path(histfile),
            "TERM": "dumb", "INPUTRC": "/dev/null", **more}


class Session:
    def __init__(self, histfile, **more):
        env = environment(histfile, **more)
        self.pid, self.tty = pty.fork()
        if self.pid == 0:
            os.chdir(home.name)
            signal.signal(signal.SIGINT, signal.SIG_DFL)
            os.execve(binary, [binary], env)
        self.pending = b""
        self.startup = self.until(PROMPT)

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

    def until(self, marker, seconds=8):
        deadline = time.monotonic() + seconds
        while marker not in self.pending:
            if not self.read(deadline - time.monotonic()):
                raise AssertionError((marker, self.pending[-500:]))
        end = self.pending.index(marker) + len(marker)
        result, self.pending = self.pending[:end], self.pending[end:]
        return result

    def type(self, keys):
        os.write(self.tty, keys)

    def run(self, line, prompt=PROMPT):
        """Run a line. Returns the lines written before the next prompt."""
        self.type(line + b"\r")
        self.until(b"\n")
        output = self.until(prompt)[:-len(prompt)]
        return output.replace(b"\r", b"").decode().splitlines()

    def leave(self, keys=b"exit\r", seconds=8):
        """Drain the terminal meanwhile, or macOS does not let the shell exit."""
        self.type(keys)
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            done, status = os.waitpid(self.pid, os.WNOHANG)
            if done:
                self.pid = 0
                os.close(self.tty)
                return os.waitstatus_to_exitcode(status)
            self.read(0.02)
        raise AssertionError(("the shell did not exit", self.pending[-500:]))

    def kill(self):
        if self.pid:
            os.kill(self.pid, signal.SIGKILL)
            os.waitpid(self.pid, 0)
            os.close(self.tty)


def equal(actual, expected):
    assert actual == expected, (actual, expected)


def script(name, body):
    with open(path(name), "w", encoding="ascii") as file:
        file.write("#!/bin/sh\n" + body)
    os.chmod(path(name), 0o700)
    return path(name)


def listing(shell):
    """The commands in the history, without numbers."""
    return [line.strip() for line in shell.run(b"fc -ln 1")]


def events(shell):
    shell.run(b"echo one two")
    equal(shell.run(b"!!"), ["echo one two", "one two"])
    equal(shell.run(b"echo !$ x"), ["echo two x", "two x"])
    equal(shell.run(b"!1"), ["echo one two", "one two"])
    equal(shell.run(b"^one^three^"), ["echo three two", "three two"])
    shell.run(b"test 1 = 1")
    equal(shell.run(b"!ec"), ["echo three two", "three two"])
    equal(shell.run(b"echo '!!' \\!\\!"), ["!! !!"])
    equal(shell.run(b"echo $!x"), ["x"])
    # A failed command is dropped whole: nothing runs and nothing is recorded.
    output = shell.run(b"echo ran; !nothing")
    assert len(output) == 1 and "event not found" in output[0], output
    equal(shell.run(b"echo status=$?"), ["status=1"])
    equal(shell.run(b"echo multi &&", CONTINUATION), [])
    output = shell.run(b"!nothing")
    assert len(output) == 1 and "event not found" in output[0], output
    equal(shell.run(b"echo $?"), ["1"])
    # Printed and recorded, but not run.
    equal(shell.run(b"!1:p"), ["echo one two"])
    equal(listing(shell), [
        "echo one two", "echo one two", "echo two x", "echo one two",
        "echo three two", "test 1 = 1", "echo three two",
        "echo '!!' \\!\\!", "echo $!x", "echo status=$?", "echo $?",
        "echo one two"])


def recall(shell):
    shell.run(b"echo first")
    shell.run(b"echo second")
    equal(shell.run(b"\x1b[A\x1b[A"), ["first"])
    shell.type(b"\x12")
    shell.until(b"search")
    shell.type(b"sec")
    shell.until(b"second")
    equal(shell.run(b""), ["second"])
    # An interrupted line is not recorded.
    shell.type(b"echo lost\x1b[D")
    shell.until(b"lost")
    time.sleep(0.1)
    shell.type(b"\x03")
    shell.until(PROMPT)
    equal(shell.run(b"\x1b[A"), ["second"])
    assert "echo lost" not in listing(shell)


def whole_commands(shell):
    equal(shell.run(b"echo 'a", CONTINUATION), [])
    # The line starts inside the quotes.
    equal(shell.run(b"!!b'"), ["a", "!!b"])
    equal(shell.run(b"echo x &&", CONTINUATION), [])
    equal(shell.run(b"echo y"), ["x", "y"])
    output = shell.run(b"echo z )")
    assert len(output) == 1 and "syntax error" in output[0], output
    shell.run(b"   ")
    # The body of a here-document is neither expanded nor recorded.
    shell.type(b"cat <<E\r")
    shell.until(CONTINUATION)
    shell.type(b"body !!\r")
    shell.until(CONTINUATION)
    shell.type(b"E\r")
    output = shell.until(PROMPT)
    assert b"\nbody !!\r\n" in output.split(CONTINUATION)[-1], output
    # What a substitution runs is not typed.
    equal(shell.run(b"echo $(echo '!!'; echo in)"), ["!! in"])
    equal(shell.run(b"fc -l 1"), [
        "1\techo 'a", "\t!!b'", "2\techo x &&", "\techo y", "3\techo z )",
        "4\tcat <<E", "5\techo $(echo '!!'; echo in)"])


def lists_and_replays(shell):
    shell.run(b"echo old old")
    shell.run(b"value=1")
    equal(shell.run(b"fc -s old=new ec"), ["echo new old", "new old"])
    equal(shell.run(b"fc -s"), ["echo new old", "new old"])
    equal(shell.run(b"fc -l 1 2"), ["1\techo old old", "2\tvalue=1"])
    equal(shell.run(b"fc -lnr 1 2"), ["\tvalue=1", "\techo old old"])
    # The replay takes the place of the fc command, but fc -l is recorded.
    equal(listing(shell), ["echo old old", "value=1", "echo new old",
                           "echo new old", "fc -l 1 2", "fc -lnr 1 2"])
    # It runs in this shell, which goes on after it, also if it fails.
    equal(shell.run(b"fc -s value=changed value"), ["changed=1"])
    equal(shell.run(b"echo $changed"), ["1"])
    shell.run(b"/bin/sh -c 'exit 7'")
    equal(shell.run(b"fc -s; echo status=$?"), ["/bin/sh -c 'exit 7'", "status=7"])
    shell.run(b"unset missing; echo ${missing?gone}")
    output = shell.run(b"fc -s")
    assert len(output) == 2 and "gone" in output[1], output
    output = shell.run(b"echo broken )")
    output = shell.run(b"fc -s; echo status=$?")
    assert output[0] == "echo broken )" and output[-1] == "status=2", output
    output = shell.run(b"fc -s nothing; echo status=$?")
    assert "no such command" in output[0] and output[1] == "status=1", output
    # In a pipeline, where the stage does nothing else, every command runs.
    shell.run(b"/bin/echo p; /bin/echo q")
    equal(shell.run(b"fc -s 2>/dev/null | cat"), ["p", "q"])
    # The rest of the line keeps its own text: jobs shows it.
    shell.run(b"echo short")
    output = shell.run(b"fc -s; /bin/sleep 5 & jobs")
    assert any("sleep 5" in line and "echo" not in line for line in output), output
    shell.run(b"unset x; type fc")
    equal(shell.run(b"type fc"), ["fc is a shell builtin"])


def editors(shell):
    editor = script("edit it", "sed 's/before/after/' \"$1\" >\"$1.new\"\n"
                    "cat \"$1.new\" >\"$1\"\nrm \"$1.new\"\necho edited\n")
    failing = script("failing", "echo 'echo wrong' >\"$1\"\nexit 3\n")
    more = script("more", "echo 'kept=yes' >>\"$1\"\n")
    shell.run(b"echo before")
    shell.run(f"FCEDIT=\"'{editor}'\"".encode())
    equal(shell.run(b"fc echo"), ["edited", "echo after", "after"])
    equal(shell.run(b"!!"), ["echo after", "after"])
    # Nothing runs if the editor fails.
    shell.run(b"echo stays")
    equal(shell.run(f"fc -e {failing}; echo status=$?".encode()), ["status=3"])
    # Assignments before fc choose the editor only. The commands of the replay
    # still run in this shell.
    shell.run(b"echo stays")
    equal(shell.run(f"FCEDIT={more} fc".encode()),
          ["echo stays", "kept=yes", "stays"])
    equal(shell.run(b"echo $kept"), ["yes"])
    shell.run(b"echo before")
    equal(shell.run(b"fc"), ["edited", "echo after", "after"])
    shell.run(b"unset FCEDIT")
    shell.run(f"FCEDIT={more} OTHER=1 fc -l 1 1".encode())
    equal(shell.run(b"echo \"<${FCEDIT-unset}${OTHER-unset}>\""), ["<unsetunset>"])


def run_case(case):
    shell = Session(case.__name__)
    try:
        case(shell)
        equal(shell.leave(), 0)
    finally:
        shell.kill()


def later_sessions():
    shell = Session("saved")
    try:
        shell.run(b"echo from the first")
        shell.run(b"echo 'two", CONTINUATION)
        shell.run(b"lines'")
        equal(shell.leave(b"\x04"), 0)
        assert stat.S_IMODE(os.stat(path("saved")).st_mode) == 0o600
        shell = Session("saved")
        equal(shell.run(b"!1"), ["echo from the first", "from the first"])
        equal(listing(shell), ["echo from the first", "echo 'two", "lines'",
                               "echo from the first"])
        # The status of exit in a replay is the status of the shell.
        shell.run(b"test 1 = 1 || exit 9")
        equal(shell.leave(b"fc -s 1=2 test\r"), 9)
        shell = Session("saved")
        equal(listing(shell)[-1], "test 2 = 1 || exit 9")
        equal(shell.leave(), 0)
        # An empty HISTFILE means that there is no file.
        shell = Session("unused", HISTFILE="")
        shell.run(b"echo unsaved")
        equal(shell.leave(), 0)
        assert not os.path.exists(path(".42sh_history"))
    finally:
        shell.kill()


def device_history():
    """HISTFILE=/dev/null starts silently and keeps history for the session only."""
    shell = Session("/dev/null")
    try:
        assert b"42sh:" not in shell.startup and b"Invalid" not in shell.startup, shell.startup
        equal(shell.run(b"echo kept for now"), ["kept for now"])
        equal(shell.leave(), 0)
    finally:
        shell.kill()
    # The check also runs without a terminal, where stderr must stay empty.
    result = subprocess.run([binary, "-c", "echo ok"], env=environment("/dev/null"),
                            capture_output=True, timeout=20, check=False)
    assert result.stdout == b"ok\n" and result.stderr == b"", result


def without_terminal():
    """Scripts neither expand nor record, and fc fails without harm."""
    for options in ({"args": [binary, "-c", "echo '!!' !!; fc -s; echo $?; fc -l"]},
                    {"args": [binary], "input": b"echo '!!' !!\nfc -s\necho $?\nfc -l\n"}):
        result = subprocess.run(env=environment("script"), capture_output=True,
                                timeout=20, check=False, **options)
        assert result.stdout == b"!! !!\n1\n", result
        assert result.returncode == 0, result
        assert result.stderr.count(b"\n") == 1, result
    assert not os.path.exists(path("script"))


with home:
    for case in (events, recall, whole_commands, lists_and_replays, editors):
        run_case(case)
    later_sessions()
    without_terminal()
    device_history()
