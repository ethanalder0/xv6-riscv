// bankertest: deadlock with and without the Banker's algorithm.
//
//   bankertest            run both scenarios, without and with avoidance
//   bankertest classic    two processes, each grabs one resource then wants the other
//   bankertest textbook   the 5-process / 3-resource example from the textbook
//
// Each process is a child that follows a script of CLAIM / REQUEST /
// RELEASE calls at fixed times. The kernel prints every decision
// ("bank: ..." lines). A process whose request fails because the kernel
// detected a deadlock exits with status 1.

#include "kernel/types.h"
#include "kernel/bank.h"
#include "kernel/sched.h"
#include "user/user.h"

#define MAXP 5

struct step {
  int t;          // tick (relative to start) at which to do this
  int req[NRES];  // extra request; all zero = "request my remaining need"
};

struct script {
  int max[NRES];
  int nsteps;
  struct step s[3];
};

static int base;

static void
at(int t) // sleep until tick base+t
{
  int d = base + t - uptime();
  if (d > 0)
    pause(d);
}

static int
call(int op, int a, int b, int c, int d)
{
  int v[4] = {a, b, c, d};
  return bank(op, v);
}

// Body of one process: claim Max, run its steps, then work and release.
static void
child(int label, struct script *sc)
{
  int alloc[NRES] = {0, 0, 0};
  call(BANK_CLAIM, sc->max[0], sc->max[1], sc->max[2], label);
  for (int i = 0; i < sc->nsteps; i++) {
    at(sc->s[i].t);
    int r[NRES];
    int all0 = 1;
    for (int k = 0; k < NRES; k++)
      if (sc->s[i].req[k])
        all0 = 0;
    for (int k = 0; k < NRES; k++)
      r[k] = all0 ? sc->max[k] - alloc[k] : sc->s[i].req[k];
    if (call(BANK_REQUEST, r[0], r[1], r[2], 0) < 0)
      exit(1); // deadlock declared: give up
    for (int k = 0; k < NRES; k++)
      alloc[k] += r[k];
  }
  pause(2); // "use" the resources
  call(BANK_RELEASE, alloc[0], alloc[1], alloc[2], 0);
  exit(0);
}

static void
run(char *title, int *total, int mode, int n, struct script *sc)
{
  int pids[MAXP], fin[MAXP], ok[MAXP];

  printf("\n===== %s: %s =====\n", title,
         mode == BANK_BANKER ? "WITH Banker's algorithm" : "WITHOUT avoidance");
  call(BANK_INIT, total[0], total[1], total[2], mode);
  base = uptime();
  for (int i = 0; i < n; i++) {
    pids[i] = fork();
    if (pids[i] == 0)
      child(i, &sc[i]);
  }
  for (int k = 0; k < n; k++) {
    int status;
    struct schedstat st;
    int pid = waitx(&status, &st);
    for (int i = 0; i < n; i++)
      if (pids[i] == pid) {
        ok[i] = (status == 0);
        fin[i] = st.etime - base;
      }
  }
  printf("--- result:");
  int all = 1;
  for (int i = 0; i < n; i++) {
    printf("  P%d %s@t=%d", i, ok[i] ? "done" : "DEADLOCKED", fin[i]);
    all &= ok[i];
  }
  printf("\n--- %s\n", all ? "all processes finished" : "deadlock: processes had to be aborted");
}

// Scenario 1: A and B, one of each. P0 takes A then wants B,
// P1 takes B then wants A.
static int classic_total[NRES] = {1, 1, 0};
static struct script classic[2] = {
  {{1, 1, 0}, 2, {{1, {1, 0, 0}}, {4, {0, 1, 0}}}},
  {{1, 1, 0}, 2, {{2, {0, 1, 0}}, {4, {1, 0, 0}}}},
};

// Scenario 2: the textbook example. Total (10,5,7).
//          Max       Allocation   then...
//   P0   7 5 3     0 1 0        t=7  request (0,2,0)   <- unsafe!
//   P1   3 2 2     2 0 0        t=3  request (1,0,2)   <- safe, granted
//   P2   9 0 2     3 0 2
//   P3   2 2 2     2 1 1
//   P4   4 3 3     0 0 2        t=5  request (3,3,0)   <- not available
// At t=9 every process asks for the rest of its maximum need.
static int tb_total[NRES] = {10, 5, 7};
static struct script textbook[5] = {
  {{7, 5, 3}, 3, {{1, {0, 1, 0}}, {7, {0, 2, 0}}, {9, {0, 0, 0}}}},
  {{3, 2, 2}, 3, {{1, {2, 0, 0}}, {3, {1, 0, 2}}, {9, {0, 0, 0}}}},
  {{9, 0, 2}, 2, {{1, {3, 0, 2}}, {9, {0, 0, 0}}}},
  {{2, 2, 2}, 2, {{1, {2, 1, 1}}, {9, {0, 0, 0}}}},
  {{4, 3, 3}, 3, {{1, {0, 0, 2}}, {5, {3, 3, 0}}, {9, {0, 0, 0}}}},
};

int
main(int argc, char *argv[])
{
  int doclassic = 1, dotext = 1;
  if (argc > 1 && strcmp(argv[1], "classic") == 0)
    dotext = 0;
  if (argc > 1 && strcmp(argv[1], "textbook") == 0)
    doclassic = 0;

  if (doclassic) {
    run("classic", classic_total, BANK_NOAVOID, 2, classic);
    run("classic", classic_total, BANK_BANKER, 2, classic);
  }
  if (dotext) {
    run("textbook", tb_total, BANK_NOAVOID, 5, textbook);
    run("textbook", tb_total, BANK_BANKER, 5, textbook);
  }
  exit(0);
}
