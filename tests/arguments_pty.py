"""Complete the arguments of commands and builtins, by what they take."""

import gzip
import os
import re
import tempfile

from completion_session import PROMPT, Session, write


MDOC = r""".Dd today
.Sh OPTIONS
Text with
.Fl w
and -y is not a definition.
.Bl -tag
.It Fl a , Fl Fl all
.It Fl f Ar file , Fl Fl file Ns = Ns Ar file
.It Fl Fl color Ns Oo Ns = Ns Ar when Oc
.It Fl -size Ns = Ns Ar n
.It Ic -name Ar pattern
.It Xo
.Fl b |
.Fl Fl both
.Xc
.It Ar file
.El
"""
MAN = r""".TH ROFF 1
.SH OPTIONS
.PP
Prose with \-y in it
\-z here.
.TP
\fB\-a\fR, \fB\-\-all\fR
Show \-x.
.TP 4
.PD 0
.BR \-f " \fIfile\fP, " \-\-file =\fIfile\fP
.TQ
.B \-q
.IP "\fB\-\-color\fR[=\fIwhen\fR]" 4
.IP \-500 4
.HP
\-\-[no\-]edit
.PP
\-c\ \fIn\fP | \-\-count=<n>
.RS 4
\-r
"""

INSERTED = [
    # The builtins, and what they take.
    ("cd al\tx", "cd alx"),
    ("cd su\t", "cd sub/"),
    ("unset ZEB\tx", "unset ZEBRA x"),
    ("export ZEB\tx", "export ZEBRA x"),
    ("read -r ZEB\tx", "read -r ZEBRA x"),
    ("readonly ZEB\tx", "readonly ZEBRA x"),
    ("command tak\t--al\tx", "command takes --all x"),
    ("export X=al\tx", "export X=alpha x"),
    ("unset -f gree\tx", "unset -f greet x"),
    ("unset ZEBRA ZED\tx", "unset ZEBRA ZED_ONE x"),
    ("unalias shor\tx", "unalias shortcut x"),
    ("type tak\tx", "type takes x"),
    ("hash tak\tx", "hash takes x"),
    ("set -o x\tx", "set -o xtrace x"),
    ("set +\tnog\tx", "set +o noglob x"),
    ("fc -e tak\tx", "fc -e takes x"),
    ("jobs -l\tx", "jobs -l x"),
    ("echo al\tx", "echo alpha x"),
    ("test al\t-eq\tx", "test alpha -eq x"),
    ("exit al\tx", "exit alx"),
    # Quotes and expansions before the word do not matter, redirections either.
    ("\"uns\"et ZEB\tx", "\"uns\"et ZEBRA x"),
    (">out uns\tZEB\tx", ">out unset ZEBRA x"),
    ("unset >al\tZEB\tx", "unset >alpha ZEBRA x"),
    ("A=1 cd su\t", "A=1 cd sub/"),
    # Each command counts for itself.
    ("cd sub; echo al\tx", "cd sub; echo alpha x"),
    ("cd $(echo al\tx", "cd $(echo alpha x"),
    ("echo $(cd su\t", "echo $(cd sub/"),
    ("if cd su\t", "if cd sub/"),
    ("for cd in al\tx", "for cd in alpha x"),
    ("{ unset ZEB\tx", "{ unset ZEBRA x"),
    ("case a in b) cd sub;; al\tx", "case a in b) cd sub;; alpha x"),
    # Aliases stand for commands, functions hide them.
    ("goto su\t", "goto sub/"),
    ("goto al\tx", "goto alx"),
    ("circle al\tx", "circle alpha x"),
    ("rmdir al\tx", "rmdir alpha x"),
    # The options of commands come from their manual pages.
    ("takes --al\tx", "takes --all x"),
    ("takes --fi\tal\tx", "takes --file=alpha x"),
    ("takes --col\tx", "takes --color x"),
    ("takes --si\t9", "takes --size=9"),
    ("takes -n\tx", "takes -name x"),
    ("takes --bo\tx", "takes --both x"),
    ("./takes --al\tx", "./takes --all x"),
    ("alias_takes --al\tx", "alias_takes --all x"),
    ("roff --al\tx", "roff --all x"),
    ("roff --fi\tal\tx", "roff --file=alpha x"),
    ("roff --cou\t3", "roff --count=3"),
    ("roff --no\tx", "roff --no-edit x"),
    ("roff --ed\tx", "roff --edit x"),
    ("packed --al\tx", "packed --all x"),
    ("linked --al\tx", "linked --all x"),
    ("admin --al\tx", "admin --all x"),
    ("takes \"--al\tx", "takes \"--all\" x"),
    ("takes -- --al\tx", "takes -- --alx"),
    ("takes > --al\tx", "takes > --alx"),
    ("unknown -da\tx", "unknown -dash x"),
    ("takes al\tx", "takes alpha x"),
    # A command behind a command.
    ("env A=1 tak\t--al\tx", "env A=1 takes --all x"),
    ("env uns\t", "env unset "),
    ("nohup cargo comm\t--am\tx", "nohup cargo commit --amend x"),
    # Subcommands have pages, too.
    ("cargo comm\tal\tx", "cargo commit alpha x"),
    ("cargo commit --am\tx", "cargo commit --amend x"),
    ("cargo --ver\tx", "cargo --version x"),
    ("git -C su\t", "git -C sub/"),
    ("make cle\tx", "make clean x"),
    ("make build/o\tx", "make build/one.o x"),
    ("pipe -\talpha", "pipe -dash alpha"),
    ("pipes -\talpha", "pipes -dash alpha"),
    ("make -f al\tx", "make -f alpha x"),
    ("make alp\tx", "make alpha x"),
    ("kill -s TE\tx", "kill -s TERM x"),
]
LISTED = [
    ("takes -", ["--all", "--both", "--color", "--file=", "--size=", "-a", "-b", "-f", "-name"]),
    ("roff -", ["--all", "--color", "--count=", "--edit", "--file=", "--no-edit", "-a", "-c",
                "-f", "-q"]),
    ("cd ", ["bin/", "share/", "sub/"]),
    ("set -o no", ["noclobber", "noexec", "noglob", "nolog", "notify", "nounset"]),
    ("unset -", ["-f", "-v"]),
    ("fc -", ["-e", "-l", "-n", "-r", "-s"]),
    ("cargo ", ["add", "commit"]),
    ("make ", ["all", "build/one.o", "clean", "two"]),
    ("unalias ", ["alias_takes", "circle", "goto", "shortcut"]),
    ("fg ", ["%1", "%2"]),
]

with tempfile.TemporaryDirectory() as directory:
    home = os.path.realpath(directory)
    pages = home + "/share/man/man1"
    for name in ("/bin", "/sub", "/share/man/man1", "/share/man/man8"):
        os.makedirs(home + name)
    for name in ("alpha", "-dash", "sub/inner"):
        write(home + "/" + name)
    for name in ("takes", "roff", "packed", "linked", "admin", "unknown", "cargo", "make",
                 "env", "nohup", "kill"):
        write(home + "/bin/" + name, "#!/bin/sh\n", 0o755)
    write(home + "/bin/hold", "#!/bin/sh\nexec /bin/sleep 30\n", 0o755)
    write(home + "/takes", "#!/bin/sh\n", 0o755)
    write(home + "/Makefile", """X := 1
Y = a:b
all two: clean # comment
clean:
\trule: not
build/one.o: one.c \\
  more: less
%.o: %.c
.PHONY: all
$(X): x
""")
    # Nobody writes to these. Completion must not wait for that.
    os.mkfifo(home + "/GNUmakefile")
    os.mkfifo(pages + "/pipe.1")
    os.mkfifo(pages + "/pipes.1.gz")
    write(pages + "/takes.1", MDOC)
    write(pages + "/roff.1", MAN)
    with gzip.open(pages + "/packed.1.gz", "wt") as file:
        file.write(MAN)
    write(pages + "/linked.1", ".so man1/takes.1\n")
    write(home + "/share/man/man8/admin.8", MAN)
    write(pages + "/cargo.1", ".TP\n\\-\\-version\n")
    write(pages + "/cargo-commit.1", ".PP\n\\-\\-amend\n")
    write(pages + "/cargo-add.1", ".PP\n\\-\\-patch\n")

    session = Session(home)
    try:
        session.run("alias shortcut=x goto='\\cd' circle=circle alias_takes='takes -a'")
        session.run("alias goto='cd -- '; greet() { true; }; rmdir() { true; }")
        session.run("hold & hold &")
        for keys, expected in INSERTED:
            # A comment keeps the line from being run, but not from the history.
            os.write(session.tty, keys.encode() + b"\x01#\r")
            session.until(re.escape(PROMPT))
            os.write(session.tty, b"fc -ln -1 -1\r")
            # Only its output begins with a tab. What is typed can be echoed twice,
            # by the terminal before the editor is ready and then by that.
            output = session.until(rb"\n\t[^\n]*\r\n[^\n]*" + re.escape(PROMPT))
            line = output[output.rindex(b"\n\t") + 2:].split(b"\r\n")[0].decode()
            assert line == "#" + expected, (keys, expected, line)
        for keys, expected in LISTED:
            found = session.listing(keys)
            assert found == expected, (keys, found)
        # MANPATH comes first.
        os.makedirs(home + "/sub/man1")
        write(home + "/sub/man1/takes.1", ".TP\n\\-\\-mine\n")
        session.run("MANPATH=$HOME/sub")
        os.write(session.tty, b"takes --mi\t")
        session.until(rb"--mine ")
    finally:
        session.close()
print("arguments PTY: all cases passed")
