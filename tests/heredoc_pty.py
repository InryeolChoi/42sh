"""Verify tab-stripping here-documents through the interactive PTY path."""

import errno
import os
import pty
import select
import signal
import sys
import time


PROMPT = b"42sh$ "
shell = os.path.abspath(sys.argv[1])
pid, terminal = pty.fork()
if pid == 0:
    # A background job of a script ignores it, and so would the commands here.
    signal.signal(signal.SIGINT, signal.SIG_DFL)
    os.environ.update(TERM="xterm", INPUTRC="/dev/null", HISTFILE="")
    os.execv(shell, [shell])


pending = b""


def until(marker):
    """Read up to the marker. What comes behind it is left for the next call."""
    global pending
    deadline = time.monotonic() + 8
    while marker not in pending:
        remaining = deadline - time.monotonic()
        if remaining <= 0 or not select.select([terminal], [], [], remaining)[0]:
            raise AssertionError((marker, pending))
        try:
            chunk = os.read(terminal, 4096)
        except OSError as error:
            if error.errno != errno.EIO:
                raise
            chunk = b""
        if not chunk:
            raise AssertionError((marker, pending))
        pending += chunk
    end = pending.index(marker) + len(marker)
    result, pending = pending[:end], pending[end:]
    return result


def until_prompt(marker):
    """Read up to the marker and the next prompt behind it."""
    return until(marker) + until(PROMPT)


try:
    until(PROMPT)
    os.write(terminal, b"cat <<-END\r")
    until(b"> ")
    os.write(terminal, b"\tstripped\r")
    until(b"> ")
    os.write(terminal, b"\tEND\r")
    out = until(PROMPT)
    assert b"stripped" in out, out
    assert b"\tstripped" not in out, out

    # Everything at once, as when it is pasted. What follows is a command again.
    os.write(terminal, b"cat <<-END\r\tahead$((1+1))\r\tEND\recho next$((1+1))\r")
    out = until_prompt(b"next2\r\n")
    assert b"ahead2\r\n" in out, out
    # A terminal can mark what is pasted. The lines count one by one all the same.
    def paste(text):
        os.write(terminal, b"\x1b[200~" + text + b"\x1b[201~\r")

    paste(b"cat <<-END\n\techo no$((1+1)) $(echo in)\n\tEND\necho mark$((1+1))")
    out = until_prompt(b"mark2\r\n")
    assert b"echo no2 in\r\n" in out and b"\nno2" not in out, out
    paste(b"cat <<A <<B; echo 'q\nr'\n1\nA\nlast$((1+1))\nB\n\necho mark$((1+1))\n")
    out = until_prompt(b"mark2\r\n")
    assert b"last2\r\nq\r\nr\r\n" in out, out
    # The rest of the text can also be typed.
    paste(b"cat <<END\npasted")
    os.write(terminal, b"typed$((1+1))\rEND\r")
    until_prompt(b"pasted\r\ntyped2\r\n")
    # An error does not hold up the lines behind it, but an interrupt drops them.
    paste(b"echo a )\necho after$((1+1))")
    until_prompt(b"after2\r\n")
    # It does so whatever else runs on the line that is interrupted.
    for rest in (b"", b"; /bin/true", b"; (exit 0)", b" || /bin/echo no", b"; sleep 0 | cat"):
        paste(b"echo up$((1+1)); sleep 30" + rest + b"\necho dropped$((1+1))")
        until(b"up2\r\n")
        time.sleep(0.2)
        os.write(terminal, b"\x03")
        out = until(PROMPT)
        os.write(terminal, b"echo done$((1+1)) status$?\r")
        out += until_prompt(b"done2 status")
        assert b"dropped2" not in out, (rest, out)
        assert rest or b"done2 status130\r\n" in out, out
    # The status of the interrupt is no reason to drop anything later.
    os.write(terminal, b"(exit 130)\r")
    until(PROMPT)
    paste(b"# comment\necho kept$((1+1))")
    until_prompt(b"kept2\r\n")

    # An interrupt drops the command.
    os.write(terminal, b"cat <<END\rtext\r")
    until(b"> text\r\n")
    time.sleep(0.2)
    os.write(terminal, b"\x03")
    until(PROMPT)
    os.write(terminal, b"echo status$?\r")
    until_prompt(b"status130\r\n")
    # So does the end of the input, but the shell goes on.
    os.write(terminal, b"cat <<END\rtext\r\x04")
    until_prompt(b"unexpected end of here-document")
    os.write(terminal, b"echo status$?\r")
    until_prompt(b"status2\r\n")
    os.write(terminal, b"\x04")
    deadline = time.monotonic() + 8
    while time.monotonic() < deadline:
        done, status = os.waitpid(pid, os.WNOHANG)
        if done:
            pid = 0
            assert os.waitstatus_to_exitcode(status) == 0, status
            break
        if select.select([terminal], [], [], 0.05)[0]:
            try:
                os.read(terminal, 4096)
            except OSError as error:
                if error.errno != errno.EIO:
                    raise
    else:
        raise AssertionError("EOF did not exit")
finally:
    if pid:
        os.kill(pid, signal.SIGKILL)
        os.waitpid(pid, 0)
    os.close(terminal)
