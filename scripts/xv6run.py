#!/usr/bin/env python3
"""Boot xv6 in QEMU, type shell commands, print/save the output, shut down.

Usage (inside the xv6-env container, from the repo root):
    python3 scripts/xv6run.py [--cpus N] [--sched RR|FCFS] [--out FILE] "cmd1" ["cmd2" ...]

Example:
    python3 scripts/xv6run.py --cpus 1 --out results/fcfs.txt "schedtest"
"""
import argparse, os, subprocess, sys, time

ap = argparse.ArgumentParser()
ap.add_argument("--cpus", default="1")
ap.add_argument("--sched", default="RR")
ap.add_argument("--out")
ap.add_argument("--timeout", type=int, default=300, help="seconds per command")
ap.add_argument("cmds", nargs="+")
a = ap.parse_args()

subprocess.run(["make", "-s", f"SCHED={a.sched}", "kernel/kernel", "fs.img"], check=True)
q = subprocess.Popen(["make", "-s", "qemu", f"CPUS={a.cpus}", f"SCHED={a.sched}"],
                     stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
os.set_blocking(q.stdout.fileno(), False)
out = ""

def read_until(marker, start, timeout):
    global out
    end = time.time() + timeout
    while time.time() < end:
        chunk = q.stdout.read()
        if chunk:
            s = chunk.decode(errors="replace")
            out += s
            sys.stdout.write(s); sys.stdout.flush()
            if marker in out[start:]:
                return True
        else:
            time.sleep(0.05)
    return False

if not read_until("$ ", 0, 60):
    sys.exit("xv6 did not boot")
for c in a.cmds:
    mark = len(out)
    q.stdin.write((c + "\n").encode()); q.stdin.flush()
    # wait until the shell prints its next prompt after our command
    if not read_until("\n$ ", mark, a.timeout):
        print(f"\n[timed out waiting for '{c}']")
        break

q.stdin.write(b"\x01x"); q.stdin.flush()   # Ctrl-a x: quit QEMU
try:
    q.wait(timeout=10)
except subprocess.TimeoutExpired:
    q.kill()
print()
if a.out:
    os.makedirs(os.path.dirname(a.out) or ".", exist_ok=True)
    with open(a.out, "w") as f:
        f.write(f"# xv6 SCHED={a.sched} CPUS={a.cpus} commands={a.cmds}\n")
        f.write(out.replace("\r", ""))
