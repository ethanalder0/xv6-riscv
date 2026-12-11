// Resource manager with Banker's-algorithm deadlock avoidance.
//
// xv6 itself has no notion of "resources" that processes request and
// release (it avoids deadlock on its own locks purely by lock ordering).
// This module adds a pool of NRES resource types. Processes:
//   1. CLAIM  their maximum need (Max),
//   2. REQUEST resources (blocks, sleeping, until the request is granted),
//   3. RELEASE them (also done automatically when a process exits).
//
// Two modes, chosen by BANK_INIT:
//   BANK_NOAVOID  grant a request whenever it fits in Available. Processes
//                 can deadlock; when every registered process is blocked we
//                 report "DEADLOCK" and fail all their requests.
//   BANK_BANKER   pretend to grant, run the safety algorithm, and only
//                 really grant if the new state is SAFE; otherwise the
//                 process sleeps and is re-checked after every release.

#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "bank.h"

struct client {
  int pid;          // 0 = slot unused
  int label;        // name used in the log, e.g. P0..P4
  int max[NRES];    // declared maximum need
  int alloc[NRES];  // currently allocated
  int waiting;      // blocked inside a REQUEST
};

static struct {
  struct spinlock lock;
  int mode;
  int total[NRES];
  int avail[NRES];
  struct client c[NPROC];
  int epoch;        // bumped when a deadlock is detected
} bank;

void
bankinit(void)
{
  initlock(&bank.lock, "bank");
}

static struct client *
findclient(int pid)
{
  for (int i = 0; i < NPROC; i++)
    if (bank.c[i].pid == pid)
      return &bank.c[i];
  return 0;
}

static void
printvec(int *v)
{
  printk("[%d %d %d]", v[0], v[1], v[2]);
}

// The Banker's safety algorithm. Caller holds bank.lock.
// Tentatively give `req` to client `me`, then check whether there is an
// order (a "safe sequence") in which every client can get its remaining
// need (Max - Allocation) and finish. Fills seq[] with labels.
// Returns 1 if safe. Does not modify the real state.
static int
safe(struct client *me, int *req, int *seq, int *nseq)
{
  // static, not on the stack: xv6 kernel stacks are only 4 KB.
  // Safe because bank.lock is held, so only one CPU is in here at a time.
  static int need[NPROC][NRES], alloc[NPROC][NRES], finish[NPROC];
  int work[NRES];

  for (int r = 0; r < NRES; r++)
    work[r] = bank.avail[r] - req[r];          // Work = Available - Request
  for (int i = 0; i < NPROC; i++) {
    struct client *c = &bank.c[i];
    finish[i] = (c->pid == 0);                 // unused slots are "done"
    for (int r = 0; r < NRES; r++) {
      alloc[i][r] = c->alloc[r] + (c == me ? req[r] : 0);
      need[i][r] = c->max[r] - alloc[i][r];    // Need = Max - Allocation
    }
  }

  *nseq = 0;
  for (int progress = 1; progress;) {
    progress = 0;
    for (int i = 0; i < NPROC; i++) {
      if (finish[i])
        continue;
      int ok = 1;
      for (int r = 0; r < NRES; r++)
        if (need[i][r] > work[r])
          ok = 0;
      if (ok) {                                // Need_i <= Work: i can finish,
        for (int r = 0; r < NRES; r++)         // then it returns what it holds
          work[r] += alloc[i][r];
        finish[i] = 1;
        seq[(*nseq)++] = bank.c[i].label;
        progress = 1;
      }
    }
  }
  for (int i = 0; i < NPROC; i++)
    if (!finish[i])
      return 0;
  return 1;
}

static int
bank_init(int *v)
{
  if (v[3] != BANK_NOAVOID && v[3] != BANK_BANKER)
    return -1;
  acquire(&bank.lock);
  bank.mode = v[3];
  for (int r = 0; r < NRES; r++)
    bank.total[r] = bank.avail[r] = v[r];
  for (int i = 0; i < NPROC; i++)
    bank.c[i].pid = 0;
  printk("\nbank: init, total=");
  printvec(bank.total);
  printk(", mode=%s\n", bank.mode == BANK_BANKER ? "BANKER (avoidance)" : "NO AVOIDANCE");
  release(&bank.lock);
  return 0;
}

static int
bank_claim(int *v)
{
  struct proc *p = myproc();
  acquire(&bank.lock);
  struct client *c = findclient(p->pid);
  if (c == 0)
    c = findclient(0);
  for (int r = 0; r < NRES; r++) {
    if (c == 0 || v[r] < 0 || v[r] > bank.total[r]) {
      release(&bank.lock);
      return -1;
    }
  }
  c->pid = p->pid;
  c->label = v[3];
  c->waiting = 0;
  for (int r = 0; r < NRES; r++) {
    c->max[r] = v[r];
    c->alloc[r] = 0;
  }
  release(&bank.lock);
  return 0;
}

static int
bank_request(int *req)
{
  struct proc *p = myproc();
  static int seq[NPROC]; // protected by bank.lock
  int nseq = 0;

  acquire(&bank.lock);
  struct client *c = findclient(p->pid);
  if (c == 0) {
    release(&bank.lock);
    return -1;
  }
  for (int r = 0; r < NRES; r++) {
    if (req[r] < 0 || c->alloc[r] + req[r] > c->max[r]) { // exceeds claim
      release(&bank.lock);
      return -1;
    }
  }

  printk("bank: P%d requests ", c->label);
  printvec(req);

  int said_wait = 0;
  for (;;) {
    int fits = 1;
    for (int r = 0; r < NRES; r++)
      if (req[r] > bank.avail[r])
        fits = 0;

    int ok = fits;
    if (fits && bank.mode == BANK_BANKER)
      ok = safe(c, req, seq, &nseq);

    if (ok) {
      for (int r = 0; r < NRES; r++) {
        bank.avail[r] -= req[r];
        c->alloc[r] += req[r];
      }
      if (said_wait) {
        printk("bank: P%d (woken) request ", c->label);
        printvec(req);
      }
      printk(" -> GRANTED, available now ");
      printvec(bank.avail);
      if (bank.mode == BANK_BANKER) {
        printk(", safe sequence:");
        for (int i = 0; i < nseq; i++)
          printk(" P%d", seq[i]);
      }
      printk("\n");
      release(&bank.lock);
      return 0;
    }

    if (!said_wait) {
      printk(fits ? " -> WAIT (would be UNSAFE)\n" : " -> WAIT (not available)\n");
      said_wait = 1;
    }

    // Deadlock detection (no-avoidance mode): if every registered process
    // is now blocked in a request, nobody can ever release anything.
    c->waiting = 1;
    int nclients = 0, nwaiting = 0;
    for (int i = 0; i < NPROC; i++) {
      if (bank.c[i].pid) {
        nclients++;
        nwaiting += bank.c[i].waiting;
      }
    }
    if (nwaiting == nclients) {
      printk("bank: DEADLOCK! all %d processes are waiting for each other\n", nclients);
      bank.epoch++;           // tell the other sleepers to give up
      c->waiting = 0;
      wakeup(&bank);
      release(&bank.lock);
      return -1;
    }
    if (killed(p)) {
      c->waiting = 0;
      release(&bank.lock);
      return -1;
    }

    // Sleep until some process releases resources (or a deadlock is declared).
    int epoch = bank.epoch;
    sleep_prepare(&bank);
    release(&bank.lock);
    sleep();
    acquire(&bank.lock);
    c->waiting = 0;
    if (bank.epoch != epoch) { // deadlock declared while we slept
      release(&bank.lock);
      return -1;
    }
  }
}

// Return resources; caller holds bank.lock.
static void
give_back(struct client *c, int *rel)
{
  for (int r = 0; r < NRES; r++) {
    bank.avail[r] += rel[r];
    c->alloc[r] -= rel[r];
  }
  // Every sleeper is about to wake up and re-check its request, so none
  // of them count as "blocked" for deadlock detection until it re-sleeps.
  for (int i = 0; i < NPROC; i++)
    bank.c[i].waiting = 0;
  wakeup(&bank);
}

static int
bank_release(int *rel)
{
  struct proc *p = myproc();
  acquire(&bank.lock);
  struct client *c = findclient(p->pid);
  if (c == 0) {
    release(&bank.lock);
    return -1;
  }
  for (int r = 0; r < NRES; r++) {
    if (rel[r] < 0 || rel[r] > c->alloc[r]) {
      release(&bank.lock);
      return -1;
    }
  }
  give_back(c, rel);
  printk("bank: P%d releases ", c->label);
  printvec(rel);
  printk(", available now ");
  printvec(bank.avail);
  printk("\n");
  release(&bank.lock);
  return 0;
}

// Called from kexit(): a process that exits returns everything it holds.
void
bank_exit(struct proc *p)
{
  acquire(&bank.lock);
  struct client *c = findclient(p->pid);
  if (c) {
    give_back(c, c->alloc);
    c->pid = 0;
  }
  release(&bank.lock);
}

int
bank_op(int op, int *v)
{
  switch (op) {
  case BANK_INIT:    return bank_init(v);
  case BANK_CLAIM:   return bank_claim(v);
  case BANK_REQUEST: return bank_request(v);
  case BANK_RELEASE: return bank_release(v);
  }
  return -1;
}
