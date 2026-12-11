# Topic 4 — Starvation: Priority Scheduling and Aging

**Demo:** `.\xv6.ps1 demo priority` (or type `priotest` inside xv6)

## 1. What changed, in one paragraph

xv6 has **no priorities**: its round robin scheduler treats every runnable
process the same. I added two policies. **PRIORITY** is preemptive priority
scheduling: always run the runnable process with the best priority. **PRIORITY
+ AGING** is the same, except a process's priority improves the longer it
waits. Plain priority scheduling has a well-known flaw, **starvation**: a
low-priority process can wait indefinitely while higher-priority work keeps the
CPU busy. Aging fixes this. The demo runs the same three jobs under RR
(the original), PRIORITY and PRIORITY+AGING and shows the low-priority job being
starved, then rescued.

Priority 0 is the **highest** and 20 the lowest (the textbook/Unix convention).
New processes start at 10.

## 2. Files modified and why

This builds on the scheduler changes from Topic 1 (`setsched()`, `run_proc()`,
`waitx()`, and the policy switch in `trap.c`).

| File | Change |
|---|---|
| `kernel/sched.h` | `SCHED_PRIO`, `SCHED_AGING`, `PRIO_HIGHEST/LOWEST/DEFAULT`, `AGE_TICKS` |
| `kernel/proc.h` | `priority`, `age`, `lastrun` in `struct proc` |
| `kernel/proc.c` | `allocproc()` sets defaults; `run_proc()` resets `age` and records `lastrun`; new `effprio()`, `prio_pick()`, `age_procs()`, `setpriority()`; `scheduler()` gets a priority branch |
| `kernel/trap.c` | `clockintr()` calls `age_procs()` once per tick |
| syscall plumbing | `setpriority(pid, prio)` system call (#25) |
| `Makefile` | `make qemu SCHED=PRIO` / `SCHED=AGING` also work as boot defaults |
| `user/priotest.c` (new) | The demo |

## 3. How it works at a low level

### 3.1 Effective priority

```c
static int effprio(struct proc *p) {
  int e = p->priority;
  if (sched_policy == SCHED_AGING)
    e -= p->age / AGE_TICKS;          // waited longer → better priority
  return e < PRIO_HIGHEST ? PRIO_HIGHEST : e;
}
```

### 3.2 Choosing a process: `prio_pick()`

The same two-pass locking pattern as FCFS's `fcfs_pick()`. Pass 1 scans the
process table, holding each `p->lock` only briefly, and remembers the RUNNABLE
process with the **lowest effective priority**. **Ties go to whichever process
has the oldest `lastrun`**, meaning the one that has waited longest since it last
ran, so equal-priority processes take turns like round robin. Pass 2
re-acquires that process's lock and checks it is still RUNNABLE with the same
pid (another CPU may have taken it). It is then returned with the lock held, and
`scheduler()` `swtch()`es to it via `run_proc()`.

### 3.3 Preemption

Like RR, the priority policies are preemptive: `sched_preempt()` returns true,
so on every timer tick `usertrap()`/`kerneltrap()` call `yield()`. The scheduler
then picks again, so the CPU goes to whoever is best *now*. The interval between
decisions is one tick (~0.1 s).

### 3.4 Aging: `age_procs()`

Once per tick, `clockintr()` (CPU 0 only, right after `ticks++`) calls
`age_procs()`. Under `SCHED_AGING`, this increments `age` for every RUNNABLE
process: ready to run but not running. When `run_proc()` gives a process the
CPU, its `age` resets to 0: the boost is used up.

Taking `p->lock` inside a timer interrupt handler is safe because xv6 disables
interrupts whenever a CPU holds any spinlock (`push_off()` in `acquire()`). So
the timer can never interrupt code that already holds one of those locks, and
the handler can't deadlock against it.

**Effect:** a process at priority 5 competing with priority-0 processes waits
5 ticks, reaches effective priority 0, wins the tie-break (it has the oldest
`lastrun`), runs for 1 tick, gets its age reset, and waits again. It gets about
one tick out of every six instead of nothing.

## 4. The test: `priotest`

Three CPU-bound jobs, created in this order (so **L arrives first**, which
rules out arrival order as the explanation for what happens):

| job | priority | burst |
|---|---|---|
| L | 5 (low) | 5 |
| A | 0 (high) | 20 |
| B | 0 (high) | 20 |

The parent raises its own priority to 0 while it forks, so no child runs before
its priority is set. It then waits with `waitx()`. Each job prints its letter
after each unit of work, so the **timeline** shows who had the CPU. Each job
returns the tick at which it completed its first unit of work through its exit
status.

## 5. Results (1 CPU, `results/priority.txt`)

```
RR (xv6 default, ignores priority)
timeline: LABABLABLLABLBABABABABAB...     L finishes at ~t=20
PRIORITY (no aging)
timeline: ABABABBABAAB......ABABLLLLL     L only runs after A and B are done
PRIORITY + AGING
timeline: AABBAALBABABLABBALABABLAB...    L gets a turn roughly every 6 ticks
```

| low-priority job L | first unit done (tick) | finished (tick) |
|---|---|---|
| RR | ~3–6 | ~18–21 |
| PRIORITY | ~46–50 | ~51–55 (**starved**) |
| PRIORITY + AGING | ~11 | ~35 |

(Numbers vary by a tick or two between runs.)

- **RR** ignores priority entirely: L, the shortest job, finishes first.
- **PRIORITY:** A and B always have the better priority, so L does no
  meaningful work until both are done. That's starvation. Here it ends because A
  and B are finite; with a steady stream of high-priority jobs, L would *never*
  run.
- **PRIORITY + AGING:** L steadily gets CPU time and finishes ~20 ticks earlier,
  while A and B still get most of the CPU (they finish only a few ticks later
  than without aging).

**A subtlety you'll see:** under PRIORITY, L gets a few small slivers of CPU
before A and B finish, even though it never completes a unit of work. That's
because each job prints its letter with `write()`, and xv6's console driver
(`uartwrite()`) **sleeps** until the UART has sent the character. While both A
and B are blocked on output, L is the best *runnable* process, so it runs. This
is correct priority scheduling: priority only decides between processes that
are ready to run. It's also why the table reports "first unit done" rather than
the first time L was scheduled.

## 6. Talking points for the video

1. Show `struct proc`'s new fields and `effprio()`.
2. Walk through `prio_pick()`: the comparison, the tie-break and the two-pass locking.
3. Show `age_procs()` called from `clockintr()`; explain why taking locks in an interrupt handler is safe here.
4. Run `priotest`; compare the three timelines and L's finish time; explain starvation vs aging.
