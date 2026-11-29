# gdb stack sampler for the port, run as:  gdb -q -batch -x tools/stack_sampler.py --args <game> <elf>
#
# The game runs as gdb's child, so Yama's ptrace_scope=1 does not block it. While the file named by
# STACK_SAMPLER_FLAG exists, a timer process interrupts the game with SIGUSR2 every STACK_SAMPLER_INTERVAL
# seconds; gdb then records every thread's backtrace into STACK_SAMPLER_OUT and continues. That shows
# where threads WAIT (sleep, futex, poll), which a CPU profiler does not. The runtime commits guest
# pages from a SIGSEGV handler, so SIGSEGV (and SIGXFSZ, SIGPIPE) pass through silently.
import gdb
import os
import subprocess
import time

FLAG = os.environ.get("STACK_SAMPLER_FLAG", "")
OUT = os.environ.get("STACK_SAMPLER_OUT", "stacks.txt")
INTERVAL = float(os.environ.get("STACK_SAMPLER_INTERVAL", "4"))
DEPTH = int(os.environ.get("STACK_SAMPLER_DEPTH", "14"))

for sig in ("SIGSEGV", "SIGXFSZ", "SIGPIPE", "SIG32", "SIG33", "SIG34", "SIG35"):
    gdb.execute("handle %s nostop noprint pass" % sig, to_string=True)
# gdb on Linux uses SIGSTOP itself and swallows one sent from outside, so the
# timer interrupts with SIGUSR2, which the runtime does not use.
gdb.execute("handle SIGUSR2 stop print nopass", to_string=True)   # "noprint" would imply "nostop"
gdb.execute("set pagination off")
gdb.execute("set print thread-events off")
gdb.execute("set confirm off")

# The timer is a separate shell process: gdb holds Python's GIL while `run` or
# `continue` blocks, so a Python thread here would never get to send the stop.
_timer = subprocess.Popen(
    ["bash", "-c",
     'while kill -0 "$1" 2>/dev/null; do sleep "$2";'
     ' if [ -n "$3" ] && [ -f "$3" ]; then pkill -USR2 -P "$1" -x MyGameRecomp; fi; done',
     "stack-sampler-timer", str(os.getpid()), str(INTERVAL), FLAG],
    stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

samples = 0
with open(OUT, "w") as out:
    gdb.execute("run")
    while gdb.selected_inferior().pid:
        t = time.time()
        text = gdb.execute("thread apply all bt %d" % DEPTH, to_string=True)
        out.write("=== sample %d at %.1f (bt took %.2f s)\n" % (samples, t, time.time() - t))
        out.write(text)
        out.flush()
        samples += 1
        gdb.execute("continue")
_timer.terminate()
print("stack sampler: %d samples written to %s" % (samples, OUT))
