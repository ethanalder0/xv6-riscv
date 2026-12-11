# Topic 3 — Deadlock: the Banker's Algorithm

**Demo:** `.\xv6.ps1 demo banker` (or type `bankertest` inside xv6)

## 1. What changed, in one paragraph

xv6 has no deadlock avoidance. Its only protection is for its *own* kernel
locks, and that's just a coding convention: locks are always acquired in a fixed
order (see the comments in `fs.c` and `proc.c`), and `acquire()` panics if a CPU
takes a lock it already holds. User processes have no resources they can request
and hold. I added a **kernel resource manager**: a pool of 3 resource types (A, B,
C) that processes **claim**, **request** and **release** through a new `bank()`
system call. It runs in one of two modes:

- **NO AVOIDANCE:** a request is granted whenever the resources are free. This is
  how a naive allocator behaves, and processes can deadlock. When every
  registered process is blocked, the kernel reports `DEADLOCK!` and aborts their
  requests.
- **BANKER:** before granting, the kernel runs the **Banker's safety
  algorithm**. If granting would leave the system in an *unsafe* state, the
  process is put to sleep instead, and it is re-checked whenever someone
  releases resources.

The same scripted processes are run in both modes.

## 2. Files modified and why

| File | Change |
|---|---|
| `kernel/bank.h` (new) | `NRES`, operation codes, modes (shared with user code) |
| `kernel/bank.c` (new) | The resource manager: state, safety algorithm, request/release, sleep/wakeup, deadlock detection |
| `kernel/proc.c` | `kexit()` calls `bank_exit()`, so a process that exits gives back what it holds |
| `kernel/main.c` | `bankinit()` at boot (initializes the spinlock) |
| `kernel/sysproc.c` + syscall plumbing | `bank(op, int vec[4])` system call (#26): `copyin()`s the vector from user memory |
| `Makefile` | `bank.o` in the kernel, `_bankertest` on the disk |
| `user/bankertest.c` (new) | Two scenarios, each run without and with avoidance |

## 3. The data structures (`kernel/bank.c`)

```c
static struct {
  struct spinlock lock;
  int mode;
  int total[NRES], avail[NRES];      // Available vector
  struct client c[NPROC];            // one row per process
  int epoch;                         // bumped when a deadlock is declared
} bank;

struct client { int pid, label; int max[NRES]; int alloc[NRES]; int waiting; };
```

These are exactly the textbook's matrices: **Available**, **Max** (`c[i].max`),
**Allocation** (`c[i].alloc`), and **Need = Max − Allocation** (computed when
needed). Every access happens while holding `bank.lock`.

## 4. How it works at a low level

### 4.1 `bank_request()`: the decision loop

1. Validate: the process must have claimed, and `alloc + req ≤ max`.
2. **Loop:**
   - `fits` = is `req ≤ Available`?
   - NO AVOIDANCE: grant if `fits`.
   - BANKER: grant only if `fits` **and** `safe(me, req)`.
   - **Grant:** `Available -= req`, `Allocation += req`, and return 0.
   - **Can't grant:** mark `waiting = 1`, then check for deadlock (4.3). Then
     sleep on the channel `&bank`, using xv6's sleep protocol:
     ```c
     sleep_prepare(&bank);   // p->chan = &bank, while still holding bank.lock
     release(&bank.lock);
     sleep();                // state = SLEEPING; sched() switches to the scheduler
     acquire(&bank.lock);    // woke up: re-check from the top of the loop
     ```
     Setting `p->chan` *before* releasing `bank.lock` is what prevents a lost
     wakeup. If another CPU releases resources between `release()` and `sleep()`,
     its `wakeup(&bank)` clears `p->chan`, and `sleep()` then won't actually
     sleep.

### 4.2 `safe()`: the Banker's safety algorithm

```
Work   = Available - req                 (pretend we granted it)
Alloc' = Allocation, plus req for me
Need   = Max - Alloc'
Finish[i] = false for every registered process
repeat:
   find i with !Finish[i] and Need[i] <= Work
   Work += Alloc'[i]; Finish[i] = true; append i to the safe sequence
until no such i
safe  <=>  every Finish[i] is true
```

It only *simulates* the grant. The real state is changed only if `safe()` returns
1. The safe sequence it finds is printed in the log. Implementation detail: the
temporary matrices are `static` rather than local, because an xv6 kernel stack
is a single 4 KB page and 64×3 matrices would come close to overflowing it. That
is safe because `bank.lock` is held, so only one CPU can be inside at a time.

### 4.3 Deadlock detection (NO AVOIDANCE mode)

After marking itself `waiting`, the requester counts registered processes. If
**all** of them are waiting, none of them can ever release anything, so that's
a deadlock. The kernel prints `DEADLOCK!`, increments `bank.epoch` and calls
`wakeup(&bank)`. Every sleeper sees that the epoch changed and returns −1, and
the test processes then exit. (This detects the case where *every* process is
stuck. A full detection algorithm would also find a deadlocked subset.)

When resources are released, `give_back()` clears every `waiting` flag before
`wakeup(&bank)`. Woken processes aren't blocked any more: they'll re-check and
set the flag again if they still can't proceed. Without this, a process that was
woken but hasn't run yet would still count as blocked and could trigger a false
deadlock report.

### 4.4 Release and exit

`bank_release()` / `bank_exit()` → `give_back()` adds the resources back to
Available and wakes all waiters. `kexit()` calls `bank_exit()` first, so a
process can't die holding resources.

## 5. The test: `bankertest`

Each process is a forked child following a script of `claim` / `request` /
`release` calls at fixed ticks (it uses `pause()` to wait until tick *t*). The
kernel's `bank:` log lines narrate every decision, and the parent prints who
finished and who was aborted (it collects exit status and exit time with
`waitx()`).

### Scenario 1: classic (A=1, B=1)
P0 takes A then wants B. P1 takes B then wants A.

| | Outcome |
|---|---|
| NO AVOIDANCE | P0 gets A, P1 gets B, both wait for each other → `DEADLOCK!` |
| BANKER | P1's request for B is refused as **UNSAFE** (if P1 held B, neither could finish). P0 gets B, finishes, releases. P1 wakes and finishes. |

### Scenario 2: the textbook example (total A=10, B=5, C=7)

|    | Max | Allocation | Event |
|---|---|---|---|
| P0 | 7 5 3 | 0 1 0 | t=7: requests (0,2,0) |
| P1 | 3 2 2 | 2 0 0 | t=3: requests (1,0,2) |
| P2 | 9 0 2 | 3 0 2 | |
| P3 | 2 2 2 | 2 1 1 | |
| P4 | 4 3 3 | 0 0 2 | t=5: requests (3,3,0) |

At t=9 everyone asks for the rest of their maximum.

- **P1 (1,0,2):** granted in both modes. The safe sequence printed is
  `P1 P3 P4 P0 P2`, the textbook's answer.
- **P4 (3,3,0):** waits in both modes (only (2,3,0) is available).
- **P0 (0,2,0):** the key moment. **NO AVOIDANCE grants it** (it fits), leaving
  Available = (2,1,0). At t=9 nobody's remaining need fits in (2,1,0), every
  process blocks, and you get **`DEADLOCK! all 5 processes are waiting`**.
  **BANKER refuses it as UNSAFE**, P0 sleeps, the others proceed in safe order,
  and **all 5 processes finish** (P1 at t=11, P3 at 13, P0 at 15, P2 at 17,
  P4 at 19).

Full log: `results/banker.txt`.

## 6. Observations

- An **unsafe state isn't a deadlock yet**. NO AVOIDANCE granted P0's request
  and nothing went wrong *until* t=9. Banker's refuses to *enter* unsafe states,
  because from there a deadlock *may* be unavoidable.
- **Cost:** each request runs an O(n² · m) safety check while holding a global
  lock, and processes must declare their maximum need up front. That's why real
  kernels (including Linux) don't do this for general resources: they use lock
  ordering, like xv6, or detection and recovery.
- **Cost to processes:** under Banker's, P0 waited even though resources were
  free. Avoidance trades throughput for guaranteed progress.

## 7. Talking points for the video

1. Show xv6's existing approach: lock-ordering comments, and the panic in `acquire()` on re-acquire.
2. Walk through `struct client` / `bank` and map them to Available/Max/Allocation/Need.
3. Walk through `bank_request()`'s loop and `safe()`; explain sleep_prepare/sleep/wakeup and why `p->chan` is set before releasing the lock.
4. Run `bankertest`; follow the log of the textbook scenario side by side, with the focus on P0's (0,2,0) request.
