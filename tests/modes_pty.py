"""The keys of the vi and the Readline mode, one case for each."""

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
TEXT = "foo bar-baz qux"
ESC = "\x1b"

# What is typed in command mode at the end of TEXT, and the line it leaves.
VI = [
    ("#", "#foo bar-baz qux"),
    ("^ x", "fo bar-baz qux"), ("^lx", "fo bar-baz qux"), ("^3lx", "foobar-baz qux"),
    ("hx", "foo bar-baz qx"), ("2hx", "foo bar-baz ux"),
    ("^wx", "foo ar-baz qux"), ("^3wx", "foo bar-az qux"), ("^WWx", "foo bar-baz ux"),
    ("^ex", "fo bar-baz qux"), ("^2ex", "foo ba-baz qux"), ("^eEx", "foo bar-ba qux"),
    ("bx", "foo bar-baz ux"), ("bbx", "foo bar-az qux"), ("BBx", "foo ar-baz qux"),
    ("^x", "oo bar-baz qux"), ("0x", "oo bar-baz qux"), ("^$x", "foo bar-baz qu"),
    ("|x", "oo bar-baz qux"), ("5|x", "foo ar-baz qux"),
    ("^fbx", "foo ar-baz qux"), ("^2fbx", "foo bar-az qux"),
    ("Fbx", "foo bar-az qux"), ("^fb;x", "foo bar-az qux"), ("^fb;,x", "foo ar-baz qux"),
    ("^wa1", "foo b1ar-baz qux"), ("^A1", "foo bar-baz qux1"),
    ("^wi1", "foo 1bar-baz qux"), ("I1", "1foo bar-baz qux"),
    ("^rZ", "Zoo bar-baz qux"), ("^3rZ", "ZZZ bar-baz qux"), ("^RZZ", "ZZo bar-baz qux"),
    ("^cwN", "N bar-baz qux"), ("^c2wN", "N-baz qux"), ("^wc$Z", "foo Z"),
    ("ccnew", "new"), ("^wC1", "foo 1"), ("Snew", "new"),
    ("^3x", " bar-baz qux"), ("^wX", "foobar-baz qux"), ("$3X", "foo bar-bazx"),
    ("^dw", "bar-baz qux"), ("^d2w", "-baz qux"), ("^wd$", "foo "), ("$d0", "x"),
    ("^dfb", "ar-baz qux"), ("$db", "foo bar-baz x"), ("ddinew", "new"), ("^wD", "foo "),
    ("^ywP", "foo foo bar-baz qux"), ("yyP", "foo bar-baz qufoo bar-baz quxx"),
    ("^wY$p", "foo bar-baz quxbar-baz qux"), ("^x3p", "offfo bar-baz qux"),
    ("^xxu", "oo bar-baz qux"), ("^xxuu", TEXT), ("^xxxU", TEXT), ("^dwxU", TEXT),
]
EMACS = [
    ("\x02\x04", "foo bar-baz qu"), ("\x01\x06\x04", "fo bar-baz qux"),
    ("\x01\x04\x1f", TEXT), ("\x14", "foo bar-baz qxu"),
    ("\x1bt", "foo bar-qux baz"),
]


class Session:
    def __init__(self, home, inputrc="/dev/null", **variables):
        self.pid, self.tty = pty.fork()
        if self.pid == 0:
            os.chdir(home)
            os.execve(shell, [shell], {
                "HOME": home, "PWD": home, "PATH": home, "HISTFILE": "",
                "INPUTRC": inputrc, "TERM": "dumb", "COLUMNS": "200", **variables})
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

    def line(self, keys):
        """The line that the keys leave, as the history has it."""
        self.run(keys)
        os.write(self.tty, b"fc -ln -2 -2\r")
        output = self.until(rb"\n\t[^\n]*\n[^\n]*" + re.escape(PROMPT)).decode()
        return output.split("\n\t")[-1].split("\r\n")[0]

    def close(self):
        os.kill(self.pid, signal.SIGKILL)
        # On macOS it only ends once nobody can read its output any more.
        os.close(self.tty)
        os.waitpid(self.pid, 0)


def program(path, text):
    with open(path, "w", encoding="utf-8") as file:
        file.write("#!/bin/sh\n" + text)
    os.chmod(path, 0o755)


def check(session, cases, before):
    for keys, expected in cases:
        found = session.line(TEXT + before + keys)
        assert found == expected, (keys, found, expected)


def vi_keys(home):
    session = Session(home)
    try:
        # Nothing to go to yet.
        assert "<x>" in session.run("set -o vi; show x")
    finally:
        session.close()
    session = Session(home)
    try:
        os.write(session.tty, b"set -o vi\r")
        session.until(rb"\n[^\n]*" + re.escape(PROMPT))
        check(session, VI, ESC)
        # run enters a line itself after each of these.
        session.run("show one")
        session.run("show two")
        assert "<one>" in session.run("rest" + ESC + "4k")
        assert "<two>" in session.run("rest" + ESC + "kkkk")
        assert "<two>" in session.run("rest" + ESC + "kkkj")
    finally:
        session.close()


def emacs_keys(home):
    session = Session(home)
    try:
        os.write(session.tty, b"\x10\x0e\x10")  # The history is empty.
        assert "<x>" in session.run("show x")
        check(session, EMACS, "")
        session.run("show one")
        session.run("show two")
        assert "<one>" in session.run("\x10\x10\x10\x10")
        assert "<two>" in session.run("\x10\x10\x10\x10\x10\x0e")
        # From the next line on, and back.
        assert session.line("set -o vi; echo a") == "set -o vi; echo a"
        assert session.line(TEXT + ESC + "^x") == "oo bar-baz qux"
        session.run("set -o readline")
        assert session.line(TEXT + "\x01\x04") == "oo bar-baz qux"
    finally:
        session.close()


def external_editor(home):
    program(home + "/change", "/usr/bin/sed 's/one/two/' \"$1\" >new && /bin/cat new >\"$1\"\n")
    program(home + "/vi", "echo 'show from vi' >\"$1\"\n")
    program(home + "/option", "test \"$1\" = -x && echo 'show option' >\"$2\"\n")
    session = Session(home, VISUAL="change", EDITOR="nothing")
    try:
        assert "<two>" in session.run("set -o vi\rshow one" + ESC + "v")
        assert session.line("show one" + ESC + "v") == "show two"
        assert "<older><two>" in session.run("show older one" + ESC + "v")
        assert "<option>" in session.run("VISUAL='option -x'\rshow one" + ESC + "v")
        session.run("unset VISUAL; EDITOR=change")
        assert "<two>" in session.run("show one" + ESC + "v")
        session.run("unset EDITOR")
        assert "<from><vi>" in session.run("show one" + ESC + "v")
        # Not in the middle of a command.
        assert "<a\r\nb>" in session.run("show 'a\rb'" + ESC + "v")
        session.run("set -o emacs; EDITOR=change")
        assert "<two>" in session.run("show one\x18\x05")
    finally:
        session.close()


def inputrc(home):
    with open(home + "/inputrc", "w", encoding="utf-8") as file:
        file.write("set editing-mode vi\nset no-such-variable 3\n\"\\C-x\nnonsense\n"
                   "$if 42sh\n\"\\C-g\": \"show macro\"\n$endif\n\"\\C-t\": complete\n")
    session = Session(home, inputrc=home + "/inputrc")
    try:
        assert re.search(r"\nvi +\ton", session.run("set -o"))
        assert session.line(TEXT + ESC + "^x") == "oo bar-baz qux"
        assert "<macro>" in session.run("\x07")
        assert "<inputrc>" in session.run("show inp\x14")
        session.run("set -o emacs")
        assert re.search(r"\nemacs +\ton", session.run("set -o"))
    finally:
        session.close()


with tempfile.TemporaryDirectory() as directory:
    scratch = os.path.realpath(directory)
    program(scratch + "/show", "for a; do printf '<%s>' \"$a\"; done\necho\n")
    for case in (vi_keys, emacs_keys, external_editor, inputrc):
        try:
            case(scratch)
        except AssertionError:
            print("modes_pty:", case.__name__, file=sys.stderr)
            raise
