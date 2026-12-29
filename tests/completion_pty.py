"""Complete commands, files and variables at the terminal, by context."""

import errno
import os
import pty
import re
import select
import signal
import sys
import tempfile
import time


PROMPT = b"42sh$ "
SEQUENCE = re.compile(rb"\x1b\[\?2004[hl]\r?|\x07")
shell = os.path.abspath(sys.argv[1])
LOCALE = "en_US.UTF-8" if sys.platform == "darwin" else "C.UTF-8"
NASTY = "q 'u\"o$t!`e\\"


class Session:
    def __init__(self, home, inputrc="/dev/null", term="dumb"):
        self.pid, self.tty = pty.fork()
        if self.pid == 0:
            os.chdir(home)
            os.execve(shell, [shell], {
                "HOME": home, "PWD": home, "PATH": home + "/bin", "HISTFILE": "",
                "INPUTRC": inputrc, "TERM": term, "LC_ALL": LOCALE,
                "COLUMNS": "200", "LINES": "100", "ZED_ONE": "one", "ZEBRA": "stripes",
            })
        self.pending = b""
        self.until(re.escape(PROMPT))

    def until(self, pattern, seconds=8):
        deadline = time.monotonic() + seconds
        while True:
            self.pending = SEQUENCE.sub(b"", self.pending)
            found = re.search(pattern, self.pending)
            if found:
                result = self.pending[:found.end()]
                self.pending = self.pending[found.end():]
                return result
            left = deadline - time.monotonic()
            if left <= 0 or not select.select([self.tty], [], [], left)[0]:
                raise AssertionError((pattern, self.pending))
            try:
                chunk = os.read(self.tty, 4096)
            except OSError as error:
                if error.errno != errno.EIO:
                    raise
                chunk = b""
            if not chunk:
                raise AssertionError((pattern, self.pending, "closed"))
            self.pending += chunk

    def run(self, keys):
        """Type keys and Enter. Returns the output up to the next prompt."""
        os.write(self.tty, keys.encode() + b"\recho end$((1+1))\r")
        return self.until(rb"\nend2\r\n[^\n]*" + re.escape(PROMPT)).decode()

    def listing(self, keys):
        """The candidates that a second Tab shows. The line is dropped."""
        os.write(self.tty, keys.encode() + b"\t\t")
        output = self.until(rb"\n[^\n]*\r?\n(?:[^\n]*\n)*?[^\n]*" + re.escape(PROMPT))
        os.write(self.tty, b"\x01\x0b\r")
        self.until(rb"\n[^\n]*" + re.escape(PROMPT))
        lines = output.decode().split("\r\n")[1:-1]
        return " ".join(lines).split()

    def close(self):
        os.kill(self.pid, signal.SIGKILL)
        # On macOS it only ends once nobody can read its output any more.
        os.close(self.tty)
        os.waitpid(self.pid, 0)


def write(path, text="", mode=0o644):
    with open(path, "w", encoding="utf-8") as file:
        file.write(text)
    os.chmod(path, mode)


ARGUMENTS = [
    ("show al\t", "<alpha>"),
    ("show al\tx", "<alpha><x>"),
    ("show my\t", "<my file>"),
    ("show \"my\tx", "<my file><x>"),
    ("show 'my\tx", "<my file><x>"),
    ("show my\\ f\t", "<my file>"),
    ("show m\"y f\t", "<my file>"),
    ("show q\tx", "<" + NASTY + "><x>"),
    ("show \"q\tx", "<" + NASTY + "><x>"),
    ("show 'q\tx", "<" + NASTY + "><x>"),
    ("show su\tin\t", "<sub/inner>"),
    ("show \"su\tin\tx", "<sub/inner><x>"),
    ("show su\t/x", "<sub//x>"),
    ("show ./al\t", "<./alpha>"),
    ("show ~/al\t", "<{home}/alpha>"),
    ("show $HOME/al\t", "<{home}/alpha>"),
    ("show \"${HOME}/al\t", "<{home}/alpha>"),
    ("show --file=al\t", "<--file=alpha>"),
    ("show .hid\t", "<.hidden>"),
    # The common part first, then what tells them apart.
    ("show com\t1", "<common1>"),
    # These two differ in the last byte of a character.
    ("show x\tx", "<xx>"),
    ("show x가\t", "<x가>"),
    ("show zed\t", "<zed>"),
    ("show nothing\t", "<nothing>"),
    ("show al\\\tx", "<alx>"),
    ("show 1 # al\t", "<1>"),
    ("X=al\t; show $X", "<alpha>"),
    ("X=sub:al\t; show $X", "<sub:alpha>"),
    ("show <al\t 1", "<1>"),
    ("show 1 >out\tand; show 2", "<2>"),
    # The cursor can be in front of something.
    ("show \"al\" x\x02\x02\x02\t", "<alpha><x>"),
    # Undone at once.
    ("show my\t\x1f", "<my>"),
]
VARIABLES = [
    ("show $ZED\t", "<one>"),
    ("show ${ZED\t", "<one>"),
    ("show ${ZED\tx", "<onex>"),
    ("show \"${ZED\tx\"", "<onex>"),
    ("show \"a $ZED\t b\"", "<a one b>"),
    ("show ${#ZED\t", "<3>"),
    ("LOCAL_X=here; show 1", "<1>"),
    ("show $LOCAL\t", "<here>"),
    ("show '$ZED\t'", "<$ZED>"),
    ("show $(show ${ZED\t)", "<<one>>"),
    ("show $((${ZED\t:-1}+1))", None),
]
COMMANDS = [
    ("sho\t1", "<1>"),
    ("zedt\t1", "<tool><1>"),
    ("A=1 zedt\t1", "<tool><1>"),
    (">out zedt\t1; read_out", "<tool><1>"),
    ("<al\tshow 1", "<1>"),
    ("show 1 | zedt\t2", "<tool><2>"),
    ("show 1 && zedt\t2", "<tool><2>"),
    ("show 1 ; zedt\t2", "<tool><2>"),
    ("(zedt\t2)", "<tool><2>"),
    ("{ zedt\t2; }", "<tool><2>"),
    ("show $(zedt\t2)", "<<tool><2>>"),
    ("show \"$(zedt\t2)\"", "<<tool><2>>"),
    ("show `zedt\t2`", "<<tool><2>>"),
    ("read_file <(zedt\t2)", "<tool><2>"),
    ("./too\t1", "<own><1>"),
    ("sub/ru\t1", "<own><1>"),
    ("su\t1", None),
    ("ali\tzedalias=zedtool", None),
    ("zeda\t3", "<tool><3>"),
    ("show 1 |\rzedt\t2", "<tool><2>"),
    ("show 1 \\\ral\t", "<1><alpha>"),
    ("show 'a\ral\t'", "<a\nal>"),
    ("read_in <<al\t\rtext\ral", "> text"),
]

with tempfile.TemporaryDirectory() as directory:
    home = os.path.realpath(directory)
    os.mkdir(home + "/bin")
    os.mkdir(home + "/sub")
    os.mkdir(home + "/other")
    os.mkdir(home + "/many")
    for number in range(100, 250):
        write(home + "/many/%d" % number)
    for name in ("alpha", "my file", NASTY, ".hidden", "common1", "common2",
                 "x가", "x각", "tofile", "sub/inner", "sub/second"):
        write(home + "/" + name)
    script = "#!/bin/sh\nprintf '%s'\nfor a; do printf '<%%s>' \"$a\"; done\necho\n"
    write(home + "/bin/show", script % "", 0o755)
    write(home + "/bin/zedtool", script % "<tool>", 0o755)
    write(home + "/bin/zeddata")
    write(home + "/bin/read_in", "#!/bin/sh\nexec /bin/cat\n", 0o755)
    write(home + "/bin/read_file", "#!/bin/sh\nexec /bin/cat \"$1\"\n", 0o755)
    write(home + "/bin/read_out", "#!/bin/sh\nexec /bin/cat out\n", 0o755)
    write(home + "/other/zedother", script % "<other>", 0o755)
    write(home + "/tool", script % "<own>", 0o755)
    write(home + "/sub/run", script % "<own>", 0o755)

    session = Session(home)
    try:
        for keys, expected in ARGUMENTS + VARIABLES + COMMANDS:
            output = session.run(keys).replace("\r\n", "\n")
            if expected is not None:
                expected = expected.replace("{home}", home)
                assert "\n" + expected + "\n" in output, (keys, expected, output)

        for keys, expected in (
            ("show sub/", ["inner", "run", "second"]),
            ("show com", ["common1", "common2"]),
            ("show $ZE", ["ZEBRA", "ZED_ONE"]),
            ("show \"${ZE", ["ZEBRA", "ZED_ONE"]),
            ("zed", ["zedalias", "zedtool"]),
            ("un", ["unalias", "unset"]),
            ("e", ["echo", "exit", "export"]),
            ("./", ["bin/", "many/", "other/", "sub/", "tool"]),
        ):
            found = session.listing(keys)
            assert found == expected, (keys, found)
        # Many are only shown after a question.
        for answer, shown in ((b"n", False), (b"y", True)):
            os.write(session.tty, b"show many/\t\t")
            session.until(rb"\(y or n\)")
            os.write(session.tty, answer)
            output = session.until(rb"\n" + re.escape(PROMPT) + b"show many/")
            assert (b"149" in output) == shown, output
            os.write(session.tty, b"\x01\x0b\r")
            session.until(rb"\n[^\n]*" + re.escape(PROMPT))
        # The shell's own PATH counts.
        session.run("PATH=$PATH:$HOME/other")
        assert session.listing("zed") == ["zedalias", "zedother", "zedtool"]
        session.run("unalias zedalias; PATH=$HOME/other")
        assert "<other><1>" in session.run("ze\t1")
    finally:
        session.close()
