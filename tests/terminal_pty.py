import os
import pty
import re
import select
import signal
import subprocess
import sys
import time


PROMPT = b"42sh$ "
command = [os.path.abspath(sys.argv[1])] + sys.argv[2:]
pid, tty = pty.fork()
if pid == 0:
    os.environ.update(TERM="dumb", INPUTRC="/dev/null", HISTFILE="", LC_ALL="C", PS1="42sh$ ")
    signal.signal(signal.SIGINT, signal.SIG_DFL)
    signal.signal(signal.SIGQUIT, signal.SIG_DFL)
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


def default_interrupt():
    signal.signal(signal.SIGINT, signal.SIG_DFL)


def drain(seconds):
    global pending
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        if select.select([tty], [], [], 0.1)[0]:
            pending += os.read(tty, 4096)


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


def killed_stopped_jobs_are_collected_by_wait():
    for target in (b"%%", b"$!") * 20:
        run(b"sleep 30 &")
        run(b"kill -STOP $!")
        wait_for_state(b"Stopped")
        output = run(b"kill -9 " + target + b"; wait $!; echo status=$?")
        assert b"status=137" in output, output
        listing = run(b"jobs")
        assert b"Stopped" not in listing and b"Running" not in listing, listing


def listing_process_ids_keeps_finished_jobs():
    listing = run(b"sh -c 'exit 9' & p=$!; sleep .3; jobs -p; jobs; wait $p; echo status=$?")
    assert b"Done(9)" in listing, listing
    listing = run(b"sh -c 'exit 9' & p=$!; sleep .3; jobs -p; wait $p; echo status=$?")
    assert b"status=9" in listing, listing
    listing = run(b"sh -c 'exit 8' & sleep .3; jobs -p")
    assert b"Done(8)" in listing, listing


def stop(job):
    deadline = time.monotonic() + 10
    while b"Stopped" not in run(b"kill -STOP " + job + b"; sleep .05; jobs " + job):
        assert time.monotonic() < deadline, job


def resuming_in_background_updates_last_process_id():
    run(b"sleep 30 | sleep 31 & first=$!")
    run(b"sleep 32 & second=$!")
    stop(b"%1")
    assert b"same=0" in run(b"bg %1; [ $! = $first ]; echo same=$?")
    run(b"sleep 33 & third=$!")
    assert b"same=0" in run(b"bg %1; [ $! = $third ]; echo same=$?")
    run(b"kill -9 %1 %2 %3; wait")
    run(b"sh -c 'kill -STOP $$; exit 5'")
    assert b"status=5" in run(b"bg; wait $!; echo status=$?")
    run(b"true | sh -c 'kill -STOP $$; exit 6'")
    assert b"status=6" in run(b"bg; wait $!; echo status=$?")


def reported_and_foreground_jobs_are_forgotten():
    for option in (b"", b"-l", b"%1", b"-l %1"):
        listing = run(b"sh -c 'exit 9' & p=$!; sleep .3; jobs " + option
                      + b"; wait $p; echo status=$?")
        assert b"Done(9)" in listing and b"status=127" in listing, listing
    finished = run(b"sh -c 'sleep .3; exit 7' & p=$!; fg %1; echo first=$?; "
                   b"wait $p; echo second=$?")
    assert b"first=7" in finished and b"second=127" in finished, finished
    run(b"sleep 30 & p=$!")
    stop(b"%1")
    run(b"kill -KILL $p; fg; wait $p; echo status=$?")
    assert b"status=127" in run(b"wait $p; echo status=$?")
    waited = run(b"sh -c 'exit 6' & p=$!; wait $p; echo first=$?; wait $p; echo second=$?")
    assert b"first=6" in waited and b"second=127" in waited, waited
    assert b"exit 6" not in run(b"jobs")


def signals_reach_jobs_that_just_started():
    for name, status in ((b"TERM", b"143"), (b"INT", b"130"), (b"QUIT", b"131")):
        for job in (b"(sleep .2)", b"/bin/sleep .2", b"sleep .2 | sleep .2"):
            ended = run(job + b" & kill -s " + name + b" %%; wait $!; echo status=$?")
            assert b"status=" + status in ended, ended
    stopped = run(b"(sleep .2) & kill -s TSTP %%; wait $!; echo status=$?")
    assert re.search(rb"status=1[0-9][0-9]", stopped), stopped
    run(b"kill -KILL %%; wait")
    ignored = run(b"trap '' TERM; (sleep .2; exit 4) & kill $!; wait $!; echo status=$?")
    run(b"trap - TERM")
    assert b"status=4" in ignored, ignored
    run(b"set +m")
    ignored = run(b"(sleep .2; exit 5) & kill -s INT $!; wait $!; echo status=$?")
    assert b"status=5" in ignored, ignored
    ended = run(b"(sleep .2; exit 5) & kill $!; wait $!; echo status=$?")
    assert b"status=143" in ended, ended
    run(b"set -m")


def interrupted_first_stage_ends_the_loop():
    for pipeline in (b"sh -c 'kill -INT $$' | true", b"! sh -c 'kill -INT $$' | true",
                     b"sh -c 'kill -INT $$' | sh -c 'sleep .1; exit 3'"):
        output = run(b"for i in 1 2; do " + pipeline + b"; echo turn=$i; done; echo after=$i")
        output += run(b"echo status=$?")
        assert b"turn=1" not in output and b"after=1" not in output, (pipeline, output)
        assert b"status=130" in output, (pipeline, output)
    output = run(b"for i in 1 2; do sh -c 'kill -TERM $$' | true; echo turn=$i; done")
    assert b"turn=2" in output, output


def interrupt_trap_lets_the_line_continue():
    dies = b"sh -c 'kill -INT $$'"
    dies_despite_ignoring = (b"\"" + sys.executable.encode() + b"\" -c 'import os, signal; "
                             b"signal.signal(2, signal.SIG_DFL); os.kill(os.getpid(), 2)'")
    for action, interrupted in ((b"'echo trapped'", dies), (b"''", dies_despite_ignoring)):
        run(b"trap " + action + b" INT")
        for line, expected in ((interrupted + b" | true", b"after=0"), (interrupted, b"after=130"),
                               (b"true | " + interrupted, b"after=130"),
                               (b"f() { " + interrupted + b" | true; echo in=$?; }; f",
                                b"in=0")):
            output = run(line + b"; echo after=$?")
            assert expected in output, (line, output)
            assert re.search(rb"after=\d", output), (line, output)
        output = run(b"for i in 1 2; do " + interrupted + b"; echo turn=$i; done; echo after=$i")
        assert b"turn=1" not in output and b"after=2" not in output, output
        assert b"status=130" in run(b"echo status=$?")
    run(b"trap - INT")


def interrupted_script_runs_its_traps():
    dies = "sh -c 'kill -INT $$' | true; "
    for script, expected, status in (
            ("set -m; trap 'echo T' INT; " + dies + "echo after; trap - INT; echo next",
             ["after", "next"], 0),
            ("set -m; trap 'echo one; echo two' EXIT; " + dies + "echo after", ["one", "two"], 130)):
        result = subprocess.run(command + ["-c", script], capture_output=True, text=True,
                                stdin=subprocess.DEVNULL, preexec_fn=default_interrupt, timeout=10)
        assert result.stdout.split() == expected, (script, result)
        assert result.returncode == status, (script, result)


def failed_source_in_a_pipeline_group_keeps_the_line():
    output = run(b'{ . ./no_such_source_file; echo "42""42"; } | cat')
    assert b"\r\n4242\r\n" in output, output
    output = run(b'( . ./no_such_source_file; echo "43""43" )')
    assert b"\r\n4343\r\n" in output, output


def failed_special_builtin_ends_the_shell_that_ran_it():
    output = run(b'( . ./no_such_source_file; echo "53""53" ) & wait $!; echo status=$?')
    assert b"\r\nstatus=1\r\n" in output, output
    assert b"5353" not in output, output
    output = run(b'( export 12bad=x; echo "54""54" ); echo status=$?')
    assert b"\r\nstatus=1\r\n" in output, output
    assert b"5454" not in output, output
    output = run(b'( : < ./no_such_input; echo "55""55" ); echo status=$?')
    assert b"\r\nstatus=1\r\n" in output, output
    assert b"5555" not in output, output
    output = run(b'{ export 12bad=x; echo "56""56"; } | cat; echo status=$?')
    assert b"\r\nstatus=0\r\n" in output, output
    assert b"5656" not in output, output
    output = run(b'( set -o pipefail; { export 12bad=x; echo "57""57"; } | cat; echo status=$? )')
    assert b"\r\nstatus=1\r\n" in output, output
    assert b"5757" not in output, output


def unread_commands_keep_an_interactive_subshell():
    for line in (b"( eval 'if'; echo \"61\"\"61\" )",
                 b"{ eval 'if'; echo \"61\"\"61\"; } | cat",
                 b"f() { . ./no_such_source_file; echo \"61\"\"61\"; }; f & wait $!",
                 b"( . /; echo \"61\"\"61\" ) & wait $!"):
        output = run(line)
        assert b"\r\n6161\r\n" in output, output


def failed_readonly_assignment_obeys_errexit():
    run(command[0].encode())
    run(b"set -e")
    run(b"{ readonly locked=1; locked=2; }")
    assert b"status=1" in run(b"echo status=$?")


def stopped_job_in_a_loop_keeps_the_rest_of_the_line():
    os.write(tty, b"for i in 1 2 3; do sleep 30; echo turn=$i; done; echo after=$i\r")
    read_until(b"\r\n")
    drain(1.0)
    os.write(tty, b"\x1a")
    output = read_until(PROMPT, seconds=15)
    assert b"\r\nafter=1\r\n" in output, output
    assert b"turn=1" not in output, output
    run(b"kill -9 %%; wait")
    os.write(tty, b"while true; do sleep 30; echo turn=$i; done; echo after\r")
    read_until(b"\r\n")
    drain(1.0)
    os.write(tty, b"\x1a")
    output = read_until(PROMPT, seconds=15)
    assert b"\r\nafter\r\n" in output, output
    assert b"turn=" not in output.split(b"\r\n", 1)[1], output
    run(b"kill -9 %%; wait")


def stopped_job_in_a_loop_condition_keeps_the_status():
    stopped = 128 + signal.SIGTSTP
    os.write(tty, b"until sh -c 'echo QA-JOB; read x; exit 7'; do echo tur\"\"n; done;"
                b" echo loop=$?\r")
    read_until(b"\r\nQA-JOB\r\n")
    drain(1.0)
    os.write(tty, b"\x1a")
    output = read_until(PROMPT, seconds=15)
    assert b"\r\nloop=%d\r\n" % stopped in output, output
    assert b"turn" not in output, output
    run(b"kill -9 %%; wait")
    os.write(tty, b"i=0; while [ \"$i\" = 0 ] || sh -c 'echo QA-JOB; read x; exit 7';"
                b" do i=1; false; done; echo loop=$?\r")
    read_until(b"\r\nQA-JOB\r\n")
    drain(1.0)
    os.write(tty, b"\x1a")
    output = read_until(PROMPT, seconds=15)
    assert b"\r\nloop=1\r\n" in output, output
    run(b"kill -9 %%; wait")


try:
    read_until(PROMPT)
    background_readers_stop()
    normal_exit_keeps_settings()
    signal_and_stop_restore_settings()
    killed_stopped_jobs_are_collected_by_wait()
    listing_process_ids_keeps_finished_jobs()
    resuming_in_background_updates_last_process_id()
    reported_and_foreground_jobs_are_forgotten()
    signals_reach_jobs_that_just_started()
    failed_source_in_a_pipeline_group_keeps_the_line()
    failed_special_builtin_ends_the_shell_that_ran_it()
    unread_commands_keep_an_interactive_subshell()
    failed_readonly_assignment_obeys_errexit()
    interrupted_first_stage_ends_the_loop()
    stopped_job_in_a_loop_keeps_the_rest_of_the_line()
    stopped_job_in_a_loop_condition_keeps_the_status()
    interrupt_trap_lets_the_line_continue()
    interrupted_script_runs_its_traps()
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
