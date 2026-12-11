# Code Walkthrough: How Each Change Works

This document walks through **every code change** in this repository, in four
parts (one per topic). For each part it shows what xv6 did originally, which
code changed, the code itself, and the order things execute in when the
feature runs. The per-topic write-ups in `docs/01`–`04` cover background,
test design and results. This one is about the code.

To see the raw changes yourself: `git diff fa2ddcb HEAD` (`fa2ddcb` is the
original MIT xv6 commit this repo is based on).

Line numbers below link to the current code.

---

## Part 0 — Shared plumbing: how a new system call works

Every topic is controlled from user programs through new system calls, so it
helps to know the path one takes. Using `setsched(1)` as the example:

1. **User side.** `user/user.h` declares `int setsched(int);`. `user/usys.pl`
   generates an assembly stub for each `entry("...")` line:
   ```asm
   setsched:
       li a7, SYS_setsched   # system call number in register a7
       ecall                 # trap into the kernel
       ret
   ```
   The argument (`1`) is already in register `a0` by the RISC-V calling convention.
2. **Trap.** `ecall` jumps to `uservec` in `kernel/trampoline.S`, which saves
   all user registers into the process's **trapframe** and calls `usertrap()`.
   That sees it's a system call and calls `syscall()`.
3. **Dispatch.** `syscall()` ([kernel/syscall.c:156](../kernel/syscall.c#L156))
   reads `a7` from the trapframe, looks the number up in the `syscalls[]`
   table, calls the handler, and puts the return value in `a0`, which is what
   the user program gets back:
   ```c
   p->trapframe->a0 = syscalls[num]();
   ```
4. **Handler.** `sys_setsched()` ([kernel/sysproc.c:54](../kernel/sysproc.c#L54))
   fetches the argument with `argint(0, &policy)` (it reads trapframe `a0`)
   and calls the real kernel function.
5. **Pointers.** When a system call passes a pointer (`waitx`, `bank`,
   `bcachectl`), the kernel **can't just dereference it**: it's a user
   virtual address, valid only in the process's page table. It uses
   `copyin()` / `copyout()`, which walk the process's page table to translate
   each address and copy the bytes safely.

New system calls added (`kernel/syscall.h`):

| # | Call | Handler | Used by |
|---|---|---|---|
| 23 | `waitx(int *status, struct schedstat *st)` | `sys_waitx` → `kwaitx` | Parts 1, 3, 4 |
| 24 | `setsched(int policy)` | `sys_setsched` → `setsched` | Parts 1, 4 |
| 25 | `setpriority(int pid, int prio)` | `sys_setpriority` → `setpriority` | Part 4 |
| 26 | `bank(int op, int vec[4])` | `sys_bank` → `bank_op` | Part 3 |
| 27 | `bcachectl(int policy, struct bcstat *st)` | `sys_bcachectl` → `bcache_setpolicy` / `bcache_getstats` | Part 2 |

Each one needed the same five edits: the number in `kernel/syscall.h`, an
`extern` plus a table entry in `kernel/syscall.c`, the handler in
`kernel/sysproc.c`, an `entry()` in `user/usys.pl`, and a prototype in
`user/user.h`.

---

## Part 1 — CPU scheduling: Round Robin → FCFS

### What xv6 did originally
Each CPU runs `scheduler()`, an infinite loop that walks the process table
**in order** and runs every RUNNABLE process it finds. A running process loses
the CPU on **every timer interrupt** (about every 0.1 s), because the trap
handlers call `yield()`. That forced switch is what makes it **round robin**.

### Files changed

| File | Change |
|---|---|
| `kernel/sched.h` (new) | Policy constants, `struct schedstat` |
| `kernel/proc.h` | `ctime`, `stime`, `etime`, `rtime` fields in `struct proc` |
| `kernel/proc.c` | `sched_policy` variable, timestamps, `run_proc()`, `fcfs_pick()`, scheduler branch, `setsched()`, `sched_preempt()`, `kwaitx()` |
| `kernel/trap.c` | Timer interrupt only calls `yield()` when the policy is preemptive |
| `Makefile` | `SCHED=` build option; `schedtest` added to the disk image |
| `user/schedtest.c` (new) | Demo program |

### 1.1 The policy switch — [proc.c:17](../kernel/proc.c#L17)
```c
volatile int sched_policy = SCHED_DEFAULT;
```
One global decides which policy every CPU's scheduler uses. `SCHED_DEFAULT`
comes from the Makefile (`make qemu SCHED=FCFS` compiles with
`-DSCHED_DEFAULT=SCHED_FCFS`). It's `volatile` because other CPUs change it
through `setsched()` ([proc.c:690](../kernel/proc.c#L690)), and the scheduler
loop must re-read it on every pass instead of caching it in a register.

### 1.2 Defining "first come": timestamps in `allocproc()` — [proc.c:140](../kernel/proc.c#L140)
```c
p->ctime = ticks;     // arrival time
p->stime = 0;         // not run yet
p->etime = 0;
p->rtime = 0;
```
Every `fork()` goes through `allocproc()`, which gets a pid from
`allocpid()`. pids are handed out in strictly increasing order, so **a lower
pid means the process was created earlier**. FCFS uses the pid as the arrival
order, and `ctime` records the arrival tick for measurements.

### 1.3 Picking the first arrival: `fcfs_pick()` — [proc.c:494](../kernel/proc.c#L494)
```c
// Pass 1: find the oldest RUNNABLE process
for (p = proc; p < &proc[NPROC]; p++) {
  acquire(&p->lock);
  if (p->state == RUNNABLE && (best == 0 || p->pid < bestpid)) {
    best = p; bestpid = p->pid;
  }
  release(&p->lock);
}
// Pass 2: re-lock it and make sure it's still runnable
acquire(&best->lock);
if (best->state == RUNNABLE && best->pid == bestpid)
  return best;              // returned WITH its lock held
release(&best->lock);
return 0;
```
- Each process has its own spinlock. Holding all 64 at once would block every
  other CPU, so pass 1 holds each lock only while looking at that entry.
- Between pass 1 and pass 2 another CPU might have started running the same
  process, or it might have exited and its slot been reused. Pass 2
  re-acquires the lock and **re-checks** both the state and the pid. If
  anything changed, it returns 0 and the scheduler simply tries again.
- It returns with the lock **held**, because the context-switch protocol
  requires the scheduler to hold `p->lock` across `swtch()`.

### 1.4 Running it: `run_proc()` — [proc.c:469](../kernel/proc.c#L469)
The body of the original round-robin loop, moved into a helper so every
policy shares it:
```c
if (p->stime == 0)
  p->stime = ticks ? ticks : 1;   // first time ever on a CPU
p->state = RUNNING;
c->proc = p;
swtch(&c->context, &p->context);  // ---- process runs here ----
mycpu()->intena = 0;
c->proc = 0;
```
`swtch()` (`kernel/swtch.S`) saves the scheduler's registers (`ra`, `sp`,
`s0`–`s11`) into `c->context` and loads the process's saved registers. The
process resumes exactly where it last called `sched()`. When it gives up the
CPU, it calls `sched()`, which `swtch()`es back, so `run_proc()` returns.

### 1.5 The scheduler branch — [proc.c:627](../kernel/proc.c#L627)
```c
if (sched_policy == SCHED_FCFS) {
  if ((p = fcfs_pick()) != 0) {
    run_proc(c, p);
    release(&p->lock);
    found = 1;
  }
} else if (sched_policy == SCHED_PRIO || sched_policy == SCHED_AGING) {
  ...                                   // Part 4
} else {
  // original round robin loop, now calling run_proc()
}
```
The original round-robin loop is kept unchanged (apart from calling
`run_proc()`), so `setsched(0)` gives exactly the original xv6 behavior.

### 1.6 Making FCFS non-preemptive — [trap.c:87](../kernel/trap.c#L87) and [trap.c:163](../kernel/trap.c#L163)
Original:
```c
if (which_dev == 2)      // devintr() returns 2 for a timer interrupt
  yield();
```
New:
```c
if (which_dev == 2) {
  p->rtime++;            // this tick was spent running p
  if (sched_preempt())   // false only for FCFS
    yield();
}
```
This is **the** line that changes behavior. `yield()` sets the process to
RUNNABLE and calls `sched()`, handing the CPU back to the scheduler. Under
FCFS it is skipped, so the interrupted process just carries on.

The timer still fires: `ticks` still counts and sleeping processes still wake
up. It just no longer takes the CPU away. A process under FCFS leaves the CPU
only when it:
- **exits**: `kexit()` → state ZOMBIE → `sched()`, or
- **blocks**: e.g. `wait()`, reading an empty pipe, `pause()` → `sleep()` →
  state SLEEPING → `sched()`.

The same change is made in both `usertrap()` (timer fired in user mode) and
`kerneltrap()` (timer fired while the process was in the kernel).

### 1.7 Measuring: `waitx()` — [proc.c:401](../kernel/proc.c#L401)
- `kexit()` records `p->etime = ticks` ([proc.c:380](../kernel/proc.c#L380))
  just before the process becomes a ZOMBIE.
- `kwaitx()` is the original `kwait()` plus one block
  ([proc.c:428](../kernel/proc.c#L428)). After a ZOMBIE child is found, and
  **before** `freeproc()` wipes its slot, it fills a `struct schedstat` and
  `copyout()`s it to the parent's memory.
- The original `kwait(addr)` is now just `kwaitx(addr, 0)`, so plain `wait()`
  behaves exactly as before.

### 1.8 Execution flow in the demo (1 CPU, FCFS)
1. `schedtest` calls `setsched(1)` → `sched_policy = SCHED_FCFS`.
2. It forks A, B, C, D (pids increasing). They're all RUNNABLE; the parent
   keeps running, because nothing preempts it.
3. The parent calls `waitx()` → `sleep()` → `sched()` → back in the scheduler.
4. `fcfs_pick()` returns A, the lowest pid. `run_proc()` → `swtch()` → A runs.
5. Timer ticks: `usertrap()` → `rtime++`, `sched_preempt()` is false, so A
   keeps going.
6. A finishes → `kexit()` → `sched()` → scheduler → `fcfs_pick()` → B, and so on.
7. Each exit wakes the parent; `kwaitx()` copies out that child's stats.

That's why the timeline is `AAAAAAAABBCC` instead of `ABCABCAAAAAA`, and why
short jobs behind a long one see huge waiting times (the convoy effect).

---

## Part 2 — Buffer cache replacement: LRU → FIFO

### What xv6 did originally
`kernel/bio.c` keeps 30 recently used disk blocks in memory (`NBUF`). The 30
`struct buf`s sit on a **circular doubly linked list**:
- `head.next` is the "most recently used" end,
- `head.prev` is the "evict first" end.

When a block isn't cached, `bget()` reuses the first *unused* buf found
walking backwards from `head.prev`. Whenever a buf is released, `brelse()`
moves it to the front. So the list is ordered by **last use**, and the back is
the **least recently used** block: **LRU**.

### Files changed

| File | Change |
|---|---|
| `kernel/bcache.h` (new) | `BCACHE_LRU` / `BCACHE_FIFO`, `struct bcstat` |
| `kernel/bio.c` | Policy and counters, `move_to_front()`, changes in `bget()`, `bread()`, `brelse()`, plus `bcache_setpolicy()`, `bcache_getstats()` |
| `kernel/sysproc.c` (+ plumbing) | `sys_bcachectl()` |
| `user/bcachetest.c` (new) | Demo program |

### 2.1 New state in the cache — [bio.c:35](../kernel/bio.c#L35)
```c
int policy;     // BCACHE_LRU (default) or BCACHE_FIFO
uint hits;      // bread() found the data already in memory
uint misses;    // bread() had to read the disk
```
These live inside the existing `bcache` struct, protected by the existing
`bcache.lock` spinlock.

### 2.2 The helper — [bio.c:45](../kernel/bio.c#L45)
`move_to_front(b)` unlinks a buf and re-inserts it at `head.next`. This is the
exact pointer surgery `brelse()` used to do inline, pulled out so it can be
called from two places.

### 2.3 The whole policy difference: two call sites

**In `bget()`, when recycling a buf for a block that isn't cached** —
[bio.c:106](../kernel/bio.c#L106):
```c
for (b = bcache.head.prev; b != &bcache.head; b = b->prev) {  // from the back
  if (b->refcnt == 0) {
    b->dev = dev; b->blockno = blockno; b->valid = 0; b->refcnt = 1;
    if (bcache.policy == BCACHE_FIFO)
      move_to_front(b);        // FIFO: newly loaded = newest in the queue
    ...
```

**In `brelse()`, when the last user releases a buf** —
[bio.c:156](../kernel/bio.c#L156):
```c
if (b->refcnt == 0 && bcache.policy == BCACHE_LRU)
  move_to_front(b);            // LRU: just used = most recent
```

| Event | LRU (original) | FIFO (new) |
|---|---|---|
| Block **loaded** into a buf (miss) | stays where it is | moves to the front |
| Buf **used** and released | moves to the front | stays where it is |

Both policies still evict from the back with the **same loop**. The only
thing that differs is what the list order means:
- **LRU:** ordered by *last use*. A block used constantly keeps jumping to the
  front and is never evicted.
- **FIFO:** ordered by *arrival*. A block's position never changes after it's
  loaded, so even a constantly used block drifts to the back as newer blocks
  arrive, and gets evicted.

### 2.4 Counting hits and misses — [bio.c:118](../kernel/bio.c#L118)
```c
b = bget(dev, blockno);
if (!b->valid) {
  bcache.misses++;
  virtio_disk_rw(b, 0);    // actually read the disk
  b->valid = 1;
} else {
  bcache.hits++;
}
```
Every block read in the whole kernel (files, directories, inodes, the log)
goes through `bread()`, so these counters see everything.

### 2.5 Switching policy and emptying the cache — [bio.c:186](../kernel/bio.c#L186)
`bcache_setpolicy()` sets the policy, zeroes the counters, and sets
`valid = 0` on every buf with `refcnt == 0`. That empties the cache, so each
test starts cold and both policies are measured fairly.

It's safe to discard those bufs because an unused buf is never dirty: the log
layer pins modified bufs (`bpin()` raises `refcnt`) until they've been written
to their home location on disk.

`sys_bcachectl()` ([sysproc.c:88](../kernel/sysproc.c#L88)) calls
`bcache_setpolicy()` if `policy >= 0`, then `copyout()`s the counters from
`bcache_getstats()` if a pointer was given.

### 2.6 Execution flow in the demo ("hotcold" under FIFO)
1. `bcachectl(1, 0)` → FIFO, counters at zero, cache emptied.
2. Each round reads the 16 hot blocks: `read()` → `readi()` → `bread()`.
   In round 1 they miss: `bget()` recycles bufs and moves each to the front.
3. The round then reads 6 new cold blocks, which also miss and also move to
   the front.
4. In later rounds the hot blocks hit, but under FIFO a hit doesn't move
   anything. Every round, 6 newer cold blocks arrive at the front, pushing
   the hot blocks 6 places further toward the back.
5. When a hot block reaches the back, the next miss recycles it, so the next
   round misses on it again and has to read the disk.
6. Under LRU, step 4 is different: each hot hit is followed by `brelse()`,
   which moves the block back to the front. Hot blocks are never at the back,
   so they never get evicted.

Result: 499 disk reads under FIFO vs 200 under LRU.

---

## Part 3 — Deadlock: the Banker's algorithm

### What xv6 did originally
There's nothing in xv6 for user processes to request, hold and release, so
there's nothing to deadlock on and nothing to avoid. Inside the kernel, xv6
avoids deadlock on its own locks only by convention: locks are always taken
in the same order, and `acquire()` panics if a CPU tries to take a lock it
already holds.

This part adds a **new kernel subsystem**: a resource manager. It can run with
no avoidance (so the comparison baseline can deadlock) or with the Banker's
algorithm.

### Files changed

| File | Change |
|---|---|
| `kernel/bank.h` (new) | `NRES`, operation codes, modes |
| `kernel/bank.c` (new) | The whole resource manager |
| `kernel/main.c` | `bankinit()` at boot ([main.c:28](../kernel/main.c#L28)) |
| `kernel/proc.c` | `kexit()` calls `bank_exit()` ([proc.c:353](../kernel/proc.c#L353)) |
| `kernel/sysproc.c` (+ plumbing) | `sys_bank()` |
| `Makefile` | `bank.o` added to the kernel |
| `user/bankertest.c` (new) | Demo program |

### 3.1 The data — [bank.c:27](../kernel/bank.c#L27) and [bank.c:35](../kernel/bank.c#L35)
```c
struct client {
  int pid, label;
  int max[NRES];      // Max: the most it will ever need (declared up front)
  int alloc[NRES];    // Allocation: what it holds now
  int waiting;        // blocked inside a request?
};
static struct {
  struct spinlock lock;
  int mode;
  int total[NRES], avail[NRES];   // Available
  struct client c[NPROC];
  int epoch;                      // bumped when a deadlock is declared
} bank;
```
These are the textbook's matrices: **Available**, **Max**, **Allocation**, and
**Need** = Max − Allocation (computed when needed). Every access holds
`bank.lock`.

### 3.2 Entry point — [sysproc.c:73](../kernel/sysproc.c#L73), [bank.c:310](../kernel/bank.c#L310)
`sys_bank()` reads the operation number with `argint()` and copies the
4-int vector from user memory with `copyin()`. `bank_op()` then dispatches to
`bank_init`, `bank_claim`, `bank_request` or `bank_release`.

### 3.3 `bank_request()`: the decision loop — [bank.c:158](../kernel/bank.c#L158)
```
validate: the caller has claimed, and alloc + req <= max
loop:
   fits = (req <= avail)
   ok   = fits                                  (no avoidance)
   ok   = fits && safe(me, req)                 (Banker's)
   if ok:  avail -= req; alloc += req; log GRANTED; return 0
   else:   waiting = 1
           if every registered process is waiting: log DEADLOCK; return -1
           sleep until someone releases, then loop again
```
The only difference between the two modes is the call to `safe()`
([bank.c:189](../kernel/bank.c#L189)).

### 3.4 The safety algorithm: `safe()` — [bank.c:71](../kernel/bank.c#L71)
```c
work = avail - req;                       // pretend the request is granted
alloc'[i] = alloc[i] (+ req for me);  need[i] = max[i] - alloc'[i];
finish[i] = (slot unused);
repeat until no progress:
  find i with !finish[i] && need[i] <= work
     work += alloc'[i];  finish[i] = 1;  append i to the safe sequence
return all finish[i] == 1;
```
It works on **copies** and only simulates the grant. The real state changes
only if it returns 1. The order in which processes finished in the simulation
is the **safe sequence** printed in the log.

The scratch arrays are `static` rather than on the stack because an xv6
kernel stack is only 4 KB, and these 64-row matrices would use a large chunk
of it. That's safe because only one CPU can be inside `safe()` at a time: it
runs with `bank.lock` held.

### 3.5 Sleeping and waking without losing a wakeup — [bank.c:243](../kernel/bank.c#L243)
```c
int epoch = bank.epoch;
sleep_prepare(&bank);      // p->chan = &bank, while bank.lock is still held
release(&bank.lock);
sleep();                   // state = SLEEPING, sched() -- unless already woken
acquire(&bank.lock);
c->waiting = 0;
if (bank.epoch != epoch)   // a deadlock was declared while we slept
  return -1;
```
The danger is a **lost wakeup**: another process releases resources and calls
`wakeup(&bank)` in the gap between `release(&bank.lock)` and `sleep()`, so
nobody wakes us. xv6's protocol prevents this by setting `p->chan` *before*
the lock is released. If a `wakeup()` happens in the gap, it clears
`p->chan`, and `sleep()` sees that and returns immediately instead of
sleeping.

### 3.6 Release and wakeup — [bank.c:257](../kernel/bank.c#L257)
`give_back()` adds the resources back to Available and subtracts them from
Allocation. It then clears **every** client's `waiting` flag and calls
`wakeup(&bank)`, so every waiting request loops around and re-checks.

Clearing the flags matters: a process that has been woken but hasn't run yet
isn't really blocked. If it still counted as waiting, another request could
see "everyone is waiting" and report a deadlock that isn't real.

`bank_exit()` ([bank.c:298](../kernel/bank.c#L298)), called at the start of
`kexit()`, releases everything the dying process holds and frees its slot. A
process can't exit while holding resources.

### 3.7 Deadlock detection (no-avoidance mode) — [bank.c:228](../kernel/bank.c#L228)
If every registered process is now waiting, none of them can ever release
anything, so that's a deadlock. The kernel prints `DEADLOCK!`, increments
`bank.epoch` and wakes everyone. Each sleeper sees the epoch changed and
returns −1, and the test processes exit.

This detects the case where *all* processes are stuck. A full detection
algorithm would also find a deadlocked *subset*.

### 3.8 Execution flow in the demo (textbook scenario, P0's key request)
**No avoidance:**
1. P0 calls `bank(REQUEST, {0,2,0})` → `fits` is true → GRANTED.
   Available becomes (2,1,0).
2. At t=9 every process requests its remaining need. None fits in (2,1,0), so
   each one sets `waiting` and sleeps.
3. The last one to block counts 5 of 5 waiting → `DEADLOCK!` → everyone gets −1.

**Banker's:**
1. P0's request fits, but `safe()` finds that with Available = (2,1,0) not
   every process could finish → WAIT (would be UNSAFE) → P0 sleeps.
2. P1's remaining need does fit safely → granted. P1 finishes and calls
   `bank(RELEASE)` → `give_back()` → `wakeup(&bank)`.
3. The woken processes loop and re-check. Now P3, then P0, pass the safety
   check ("(woken) request ... GRANTED"), and so on, until all five finish.

---

## Part 4 — Starvation: priority scheduling with aging

### What xv6 did originally
xv6 has no notion of priority. Round robin treats every runnable process the
same.

### Files changed

| File | Change |
|---|---|
| `kernel/sched.h` | `SCHED_PRIO`, `SCHED_AGING`, `PRIO_HIGHEST` (0), `PRIO_LOWEST` (20), `PRIO_DEFAULT` (10), `AGE_TICKS` |
| `kernel/proc.h` | `priority`, `age`, `lastrun` fields ([proc.h:100](../kernel/proc.h#L100)) |
| `kernel/proc.c` | Defaults in `allocproc()`; `run_proc()` resets `age`; `effprio()`, `prio_pick()`, `age_procs()`, `setpriority()`; scheduler branch |
| `kernel/trap.c` | `clockintr()` calls `age_procs()` ([trap.c:183](../kernel/trap.c#L183)) |
| `kernel/sysproc.c` (+ plumbing) | `sys_setpriority()` |
| `user/priotest.c` (new) | Demo program |

Part 4 reuses Part 1's infrastructure: `sched_policy`, `run_proc()`,
`waitx()` and the preemption check in `trap.c`.

### 4.1 Effective priority — [proc.c:524](../kernel/proc.c#L524)
```c
int e = p->priority;              // 0 = highest ... 20 = lowest
if (sched_policy == SCHED_AGING)
  e -= p->age / AGE_TICKS;        // waiting improves it, one level per tick
return e < PRIO_HIGHEST ? PRIO_HIGHEST : e;
```
Under PRIO, effective priority is just the base priority. Under AGING, it gets
better the longer the process has waited, never going above 0.

### 4.2 Picking a process: `prio_pick()` — [proc.c:537](../kernel/proc.c#L537)
The same two-pass locking as `fcfs_pick()` (see 1.3). The choice rule is:
```c
if (best == 0 || e < bestprio || (e == bestprio && p->lastrun < bestlast))
```
- The **lowest effective priority** wins.
- On a **tie**, the process with the oldest `lastrun` (the one that has waited
  longest since it last ran) wins. That makes equal-priority processes take
  turns like round robin, instead of one hogging the CPU.

### 4.3 Preemption
`sched_preempt()` ([proc.c:703](../kernel/proc.c#L703)) returns true for
everything except FCFS. So under PRIO and AGING, every timer tick calls
`yield()` (Part 1's `trap.c` change), and the scheduler re-runs
`prio_pick()`. A better process therefore gets the CPU within one tick.

### 4.4 Aging: `age_procs()` — [proc.c:570](../kernel/proc.c#L570), called from [trap.c:183](../kernel/trap.c#L183)
```c
// in clockintr(), on CPU 0 only, right after ticks++
age_procs();

// age_procs():
if (sched_policy != SCHED_AGING) return;
for each proc:  acquire(&p->lock); if (RUNNABLE) p->age++; release(&p->lock);
```
And in `run_proc()` ([proc.c:469](../kernel/proc.c#L469)):
```c
p->lastrun = ticks;
p->age = 0;          // it got the CPU, so its boost is used up
```
- Only RUNNABLE processes age: ready to run, but not getting the CPU. Sleeping
  processes don't.
- Taking `p->lock` inside an interrupt handler would normally risk deadlock:
  the interrupt could have arrived while this CPU already held that lock.
  xv6 rules that out, because `acquire()` turns interrupts off (`push_off()`)
  for as long as a CPU holds any spinlock. So the timer can never interrupt
  code that holds a lock.

### 4.5 Setting priorities: `setpriority()` — [proc.c:585](../kernel/proc.c#L585)
It checks the range 0–20, finds the process by pid while holding its lock, and
sets `priority`. New processes start at `PRIO_DEFAULT` (10), set in
`allocproc()`.

### 4.6 Execution flow in the demo (L: priority 5; A, B: priority 0; 1 CPU)
**PRIORITY (no aging):**
1. `priotest` calls `setsched(2)`, raises itself to priority 0 so no child can
   run before its priority is set, forks L, A, B, and calls `setpriority()`
   on each.
2. The parent sleeps in `waitx()`. `prio_pick()` compares L (5) with A and B
   (0): A wins. On each tick `yield()` runs, then it's A and B tied at 0, and
   the tie-break alternates them (`ABABAB...`).
3. L is RUNNABLE the whole time but never chosen, because 5 is always worse
   than 0: starvation. It only runs after A and B exit (`...LLLLL`).

**PRIORITY + AGING:**
1. Same start. Now `age_procs()` gives L `age++` on every tick it sits in the
   RUNNABLE state.
2. After 5 ticks, `effprio(L)` = 5 − 5 = 0, a tie with A and B. L has the
   oldest `lastrun`, so it wins the tie-break.
3. `run_proc(L)` resets L's age to 0. After one tick L is preempted, is back
   at priority 5, and starts aging again.
4. So L gets about one tick in six (`...L.....L...`) and finishes around tick
   35 instead of 47, while A and B still get most of the CPU.

**Why L gets tiny slivers even under plain PRIORITY:** each job prints a
letter with `write()`, and xv6's console driver (`uartwrite()`) **sleeps**
until the UART has sent the character. When A and B are both blocked on
output for a moment, L is the best *runnable* process, so it runs briefly.
That's correct behavior: priority only decides between processes that are
ready to run.
