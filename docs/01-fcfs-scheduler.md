# Topic 1 — CPU Scheduling: FCFS instead of Round Robin

## 1. What changed, in one paragraph

Stock xv6 uses **preemptive Round Robin (RR)**: every timer interrupt (~0.1 s,
one "tick") forces the running process to give up the CPU, and the scheduler
moves on to the next RUNNABLE entry in the process table. I added a
**non-preemptive First-Come-First-Served (FCFS)** policy: the scheduler always
picks the RUNNABLE process that *arrived first* (was created earliest), and that
process keeps the CPU until it **exits or blocks** — timer interrupts no longer
take the CPU away. The policy can be chosen at build time (`make qemu SCHED=FCFS`)
or switched at runtime with a new `setsched()` system call, so both policies can
be compared in the same boot. A second new system call, `waitx()`, reports
per-process timing so we can measure the difference.

## 2. Background: how xv6 schedules (unmodified)

Each CPU runs its own **scheduler thread** (`scheduler()` in `kernel/proc.c`),
started from `main()` and never returning. Processes and the scheduler hand the
CPU back and forth with `swtch()` (`kernel/swtch.S`), which saves the callee-saved
registers (`ra`, `sp`, `s0`–`s11`) of one `struct context` and loads another.

```
scheduler thread                       process P
----------------                       ---------
pick P (RUNNABLE), P->state=RUNNING
swtch(&cpu->context, &P->context) ───▶ resumes where it last called sched()
                                       ... runs user code ...
                                       timer interrupt → usertrap()
                                       → yield(): P->state = RUNNABLE
                                       → sched(): swtch(&P->context, &cpu->context)
returns from swtch  ◀────────────────
release P->lock, continue loop
```

The **only** thing that makes xv6 preemptive is this code in `kernel/trap.c`:

```c
if (which_dev == 2)   // devintr() returns 2 for a timer interrupt
    yield();
```

It appears twice: in `usertrap()` (timer fired while in user mode) and in
`kerneltrap()` (timer fired while executing in the kernel). The timer is
re-armed every 1,000,000 cycles in `clockintr()` (~0.1 s in QEMU).

The RR "choice" is simply a linear scan: `for (p = proc; p < &proc[NPROC]; p++)`
runs every RUNNABLE process it finds, one slice each, in table order.

## 3. Files modified and why

| File | Change | Why |
|---|---|---|
| `kernel/sched.h` (new) | `SCHED_RR`/`SCHED_FCFS` constants, `struct schedstat` | Shared by kernel and user code (like `stat.h`) |
| `kernel/proc.h` | Added `ctime`, `stime`, `etime`, `rtime` to `struct proc` | Arrival/first-run/exit time and CPU ticks used, for measurement |
| `kernel/proc.c` | `sched_policy` global; `run_proc()`, `fcfs_pick()`; `scheduler()` branches on policy; `setsched()`, `sched_preempt()`, `kwaitx()`; timestamps in `allocproc()` and `kexit()` | The scheduling decision itself, plus statistics |
| `kernel/trap.c` | Timer path: `p->rtime++`, then `yield()` **only if** `sched_preempt()` | Turns off preemption under FCFS; counts CPU time |
| `kernel/syscall.h`, `syscall.c`, `sysproc.c` | `SYS_waitx` (23), `SYS_setsched` (24) | New system calls |
| `user/usys.pl`, `user/user.h` | User stubs/prototypes for `waitx`, `setsched` | So user programs can call them |
| `user/schedtest.c` (new) | Workload + measurement program | Demonstrates and compares the policies |
| `Makefile` | `SCHED ?= RR` → `-DSCHED_DEFAULT=SCHED_$(SCHED)`; stamp file to rebuild `proc.o` when it changes; `_schedtest` in `UPROGS` | Build-time selection |

## 4. How FCFS works at a low level

### 4.1 Defining "arrival": `allocproc()`

Every new process (from `fork()`) goes through `allocproc()`, which takes a pid
from `allocpid()`. `allocpid()` increments `nextpid` under `pid_lock`, so **pids
are strictly increasing in creation order**. FCFS therefore treats *lower pid =
arrived earlier*. `allocproc()` also stamps `p->ctime = ticks` and zeroes the
other counters.

### 4.2 Picking the process: `fcfs_pick()`

```c
// Pass 1: find the oldest RUNNABLE process
for (p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->state == RUNNABLE && (best == 0 || p->pid < bestpid)) { best = p; bestpid = p->pid; }
    release(&p->lock);
}
// Pass 2: re-lock and re-check
acquire(&best->lock);
if (best->state == RUNNABLE && best->pid == bestpid) return best;   // lock still held
release(&best->lock); return 0;
```

Why two passes? xv6 has one lock per process and several CPUs running
`scheduler()` at once. Holding every lock during the scan would risk deadlock and
serialize all CPUs, so each lock is held only while inspecting that entry. But
after releasing it, another CPU could grab the same process, or it could exit
and the slot be reused. Pass 2 re-acquires the lock and confirms the process is
still RUNNABLE *and still the same pid*; if not, the scheduler simply loops and
tries again. The process is returned **with its lock held**, which is what
`swtch()`'s protocol requires (the process releases it in `forkret()` or after
`sched()` returns).

### 4.3 Running it: `run_proc()` and `scheduler()`

`run_proc()` is the original body of the RR loop pulled into a helper (so both
policies share it). It records `p->stime` the first time the process ever runs
(for response time), sets `RUNNING`, `swtch()`es into the process, and returns
when the process calls `sched()`.

`scheduler()` now reads `sched_policy` each iteration:

- `SCHED_RR` → the original table-order loop, unchanged.
- `SCHED_FCFS` → `fcfs_pick()`, run it, release its lock, loop.

If nothing is runnable, both fall through to `wfi` (wait for interrupt) as before.

### 4.4 Making it non-preemptive: `trap.c`

```c
if (which_dev == 2) {          // timer interrupt
    p->rtime++;                // charge this tick to the running process
    if (sched_preempt())       // RR: true, FCFS: false
        yield();
}
```

Under FCFS the timer interrupt still happens — `ticks` still advances,
`sleep()`ing processes still wake — but the interrupted process returns straight
to where it was instead of calling `yield()`. A process therefore leaves the CPU
only by:

1. **exiting** — `kexit()` sets `ZOMBIE` and calls `sched()`, or
2. **blocking** — e.g. `wait()`, `read()` on an empty pipe/console, `pause()`;
   `sleep()` sets `SLEEPING` and calls `sched()`.

When it later wakes (`wakeup()` → `RUNNABLE`), it does **not** preempt whoever is
running; it is simply considered at the next scheduling decision, where its
original (low) pid gives it priority. So this is FCFS ordered by *process
creation time*.

### 4.5 Measuring: `waitx()`

`kexit()` stamps `p->etime = ticks` just before the process becomes a ZOMBIE.
The parent's `waitx(&status, &st)` (`kwaitx()`) does everything `wait()` does,
and additionally `copyout()`s a `struct schedstat` (pid, ctime, stime, etime,
rtime) into user memory **before** `freeproc()` erases the slot. The original
`kwait()` is now `kwaitx(addr, 0)`, so `wait()` behaves exactly as before.

From those numbers `schedtest` computes, per job:

- **response** = `stime - ctime` (time until first on a CPU)
- **turnaround** = `etime - ctime` (arrival to completion)
- **waiting** = `turnaround - rtime` (time spent RUNNABLE but not running)

## 5. The test: `schedtest`

`schedtest` forks CPU-bound children A, B, C, … in that order (so A arrives
first). Each child spins in a loop with **no system calls**, so it never blocks
— under FCFS it can only leave the CPU by exiting. The parent calls
`setsched()`, forks all children, collects each with `waitx()`, then restores the
old policy and prints a table. With no arguments it runs the same workload under
RR then FCFS and prints a comparison.

```
schedtest                 # RR then FCFS on bursts 30 5 5 5 (+ comparison)
schedtest fcfs 10 2 2     # FCFS only, custom bursts
schedtest trace 8 2 2     # each job prints its letter once per unit of work
```

One work unit ≈ 1 tick (40M loop iterations under QEMU). Run with **one CPU**
(`CPUS=1`) so the jobs actually compete; with 3 CPUs, 3 jobs run in parallel and
the differences shrink.

## 6. Results (CPUS=1, full output in `results/fcfs.txt`)

### Scenario 1 — long job first (bursts A=30, B=5, C=5, D=5): convoy effect

| avg ticks | RR | FCFS |
|---|---|---|
| response | 1.5 | 29.7 |
| turnaround | 29.0 | 42.5 |
| waiting | 16.5 | 29.7 |

Completion order — RR: **B D C A**; FCFS: **A B C D**.

Under FCFS the three 5-tick jobs sit behind the 30-tick job (B starts at tick 34).
This is the **convoy effect**: one long job at the head of the queue inflates
everyone's waiting time. RR lets each job in after ≤1 tick, so short jobs finish
first.

### Scenario 2 — visual timeline (`schedtest trace 8 2 2`)

```
RR   timeline: ABCABCAAAAAA     ← one tick each, round robin, then A alone
FCFS timeline: AAAAAAAABBCC     ← A runs to completion, then B, then C
```

This is the clearest proof of the mechanism: under RR the timer forces a
switch after every tick; under FCFS nothing does.

### Scenario 3 — short jobs first (A=5, B=5, C=5, D=30): FCFS can win

| avg ticks | RR | FCFS |
|---|---|---|
| response | 1.5 | 8.7 |
| turnaround | 26.0 | 20.7 |
| waiting | 14.0 | 8.7 |

When short jobs arrive first, FCFS has **lower** average turnaround and
waiting than RR: RR interleaves A, B and C, so all three finish late (~tick 19)
instead of at 6, 12 and 17. RR always wins on **response time**, which is why
interactive systems use it.

### Other observations

- **Context switches:** RR switches every tick; FCFS switches only on
  exit/block, so it has lower overhead (fewer `swtch()` calls, better cache
  locality).
- **Interactivity (try it live in the video):** boot with `CPUS=1`, run
  `schedtest fcfs 100 &`, then type `ls`. The prediction is that `ls` won't
  run until the 100-tick job finishes: the shell wakes up (RUNNABLE) when you
  press Enter, but under FCFS nothing takes the CPU away from the spinning
  job. The characters should still echo, because echo happens in the UART
  interrupt handler (`consoleintr()`), not in the shell process.
- **xv6's own `preempt` test hangs under FCFS — as it should.** `usertests`
  includes a test named `preempt` that forks three children running `for(;;);`
  and then expects the parent to get the CPU back to `kill()` them. With 3 CPUs
  and FCFS, the three spinners take all three CPUs and never block or exit,
  so the parent never runs again. This is **starvation**, and it's the
  textbook weakness of non-preemptive scheduling. The test exists to check
  exactly the timer-driven `yield()` that FCFS removes. Every other quick test
  passes on the FCFS kernel (`results/usertests_fcfs_cpus3.txt`), and the full
  `usertests -q` passes on the default RR boot (`results/usertests_rr_cpus3.txt`),
  showing the original path is intact.
- Measurements vary by ±1–2 ticks between runs: tick granularity is 0.1 s,
  and QEMU's speed depends on the host.

## 7. Reproduce

```powershell
.\xv6.ps1 setup                  # once: build the Docker image
.\xv6.ps1 demo fcfs              # runs all three scenarios, saves results\fcfs.txt
.\xv6.ps1 qemu -Sched FCFS       # boot with FCFS as the default, then type: schedtest
```

## 8. Talking points for the video

1. Show `trap.c` timer path: original `yield()` vs. `if (sched_preempt()) yield();`.
2. Show `scheduler()`'s two branches and walk through `fcfs_pick()`'s two-pass locking.
3. Explain `swtch()` / `sched()` hand-off and the only two ways a process leaves the CPU under FCFS.
4. Run `schedtest trace 8 2 2` — the timeline makes the difference obvious.
5. Run `schedtest` (convoy effect) and `schedtest both 5 5 5 30` (FCFS winning) and explain why.
