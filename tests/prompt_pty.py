"""The prompts, and the options that concern a terminal."""

import os
import re
import tempfile

from completion_session import PROMPT, Session, shell, write


def ask(session, line, pattern):
    os.write(session.tty, line + b"\r")
    return session.until(pattern)


with tempfile.TemporaryDirectory() as home:
    write(home + "/start", "set -o vi\nvalue=started\nalias greet='echo hello'\n")
    session = Session(home, term="xterm", extra={"ENV": "$HOME/start"})
    try:
        ask(session, b"PATH=/usr/bin:/bin; greet $value", rb"\nhello started\r\n" + re.escape(PROMPT))
        ask(session, b"set -o | grep '^vi'", rb"\nvi +\ton\r\n")
        ask(session, b"set -o emacs; PS1='$x[!] ' PS2='more '", rb"\n\[4\] ")
        ask(session, b"x=new; false", rb"\nnew\[5\] ")
        # The status stays that of the command.
        ask(session, b"echo $?", rb"\n1\r\nnew\[6\] ")
        ask(session, b"if true", rb"\nmore ")
        ask(session, b"then cat <<E", rb"\nmore ")
        ask(session, b"text", rb"\nmore ")
        ask(session, b"E", rb"\nmore ")
        ask(session, b"fi", rb"\ntext\r\nnew\[7\] ")
        # Two lines, and an error in it.
        ask(session, b"PS1='one$(printf \"\\ntwo\") '", rb"\none\r\ntwo ")
        ask(session, b"PS1='${nope?}= '", rb"parameter not set\r\n\$\{nope\?\}= ")
        # The sequence of a colour takes no place: Readline goes back to column 2.
        ask(session, b"PS1=$(printf '\\033[31mP\\033[0m ')", rb"\x1b\[31mP\x1b\[0m ")
        os.write(session.tty, b"cho typed\x01e\r")
        session.until(rb"\ntyped\r\n")
        # A command in the prompt that hangs can be interrupted.
        session.until(rb"P\x1b\[0m ")
        os.write(session.tty, b"PS1='$(echo waits >&2; sleep 30)done '\r")
        session.until(rb"\nwaits\r\n")
        os.write(session.tty, b"\x03")
        session.until(rb"done ")
        os.write(session.tty, b"\x03")
        session.until(rb"waits")
        os.write(session.tty, b"\x03")
    finally:
        session.close()

    # Job control works with -i -c, where the keyboard reaches only the job.
    session = Session(home)
    try:
        ask(session, b"PATH=/usr/bin:/bin; shell=" + shell.encode(), re.escape(PROMPT))
        ask(session, b"$shell -ic 'sleep 30; echo no'; echo after$((1+1))", rb"\r\n")
        while True:
            try:
                os.write(session.tty, b"\x03")
                output = session.until(rb"\n" + re.escape(PROMPT), 1)
                break
            except AssertionError:
                continue
        assert b"\nno\r" not in output, output
        ask(session, b"echo own$((1+1))", rb"\nown2\r\n")
        # Without its standard error the terminal is not for a user.
        ask(session, b"echo 'case $- in *i*) echo yes;; *) echo no;; esac' | $shell -s 2>/dev/null",
            rb"\nno\r\n")
    finally:
        session.close()
print("prompt PTY: all cases passed")
