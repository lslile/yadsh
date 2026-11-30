#!/usr/bin/env python3
# Interactive -i (DSM notify) coverage for the -t timeout path, driven under a
# pseudo-terminal so isatty(stdin) is true and dsh actually prompts.  The -v
# retry/continue path needs real ping behavior (network-dependent), so it is
# left to manual testing and the non-tty fallback check in dsh-dsm.test.
#
# Env (set by the automake test harness): DSH = the dsh.dsm binary,
# FAKE_RCMD = the fake remote shell (execs its argv directly).
import os, pty, select, signal, sys, time, re

DSH = os.environ["DSH"]
FAKE = os.environ["FAKE_RCMD"]

def run(args, prompt_pat, reply, timeout=20):
    pid, fd = pty.fork()
    if pid == 0:
        os.environ["DSH_PATH"] = ""      # no locale/PATH words: fake execs argv
        os.execv(DSH, [DSH] + args)
        os._exit(127)
    buf = b""
    replied = False
    deadline = time.time() + timeout
    while time.time() < deadline:
        r, _, _ = select.select([fd], [], [], 0.3)
        if fd in r:
            try:
                data = os.read(fd, 4096)
            except OSError:
                break
            if not data:
                break
            buf += data
            if not replied and re.search(prompt_pat.encode(), buf):
                os.write(fd, reply.encode())
                replied = True
    # Bound the test: if dsh is still alive (the loop hit its deadline rather
    # than the child exiting), kill it so `make check` fails fast instead of
    # blocking in waitpid forever on a hang/regression.
    try:
        wpid, status = os.waitpid(pid, os.WNOHANG)
        if wpid == 0:
            os.kill(pid, signal.SIGKILL)
            _, status = os.waitpid(pid, 0)
    except OSError:
        status = 0
    os.close(fd)
    rc = os.WEXITSTATUS(status) if os.WIFEXITED(status) else -1
    return buf.decode(errors="replace"), rc, replied

fails = []

# Case 1: a target overruns -t; grant 3 more seconds; the 2s sleep then
# completes normally (exit 0, never killed).
out, rc, saw = run(["-L", "-r", FAKE, "-n", "127.0.0.1", "-t", "1", "-i",
                    "sleep", "2"], "seconds to keep waiting", "3\n")
if not saw:
    fails.append("case1: timeout prompt never appeared")
if "killed by watchdog" in out:
    fails.append("case1: target was killed despite the extension")
if rc != 0:
    fails.append("case1: expected exit 0 after extension, got %d" % rc)

# Case 2: a target overruns -t; answer 0 (give up); it is killed.
out, rc, saw = run(["-L", "-r", FAKE, "-n", "127.0.0.1", "-t", "1", "-i", "-z",
                    "sleep", "5"], "seconds to keep waiting", "0\n")
if not saw:
    fails.append("case2: timeout prompt never appeared")
if "killed by watchdog" not in out:
    fails.append("case2: target was not killed after giving up")

if fails:
    for f in fails:
        print("FAIL", f)
    sys.exit(1)
print("notify-pty: OK")
