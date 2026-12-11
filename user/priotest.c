// priotest: starvation under priority scheduling, and how aging fixes it.
//
//   priotest      run the same 3 jobs under RR (xv6 default), PRIORITY, PRIORITY+AGING
//
// Jobs (all CPU-bound, created in this order, so L arrives FIRST):
//   L  priority 5 (low),  burst 5
//   A  priority 0 (high), burst 20
//   B  priority 0 (high), burst 20
// Priority 0 is the highest. Each job prints its letter once per unit of
// work, so the "timeline" line shows exactly who had the CPU.
// Run xv6 with one CPU (the default for .\xv6.ps1).

#include "kernel/types.h"
#include "kernel/sched.h"
#include "user/user.h"

#define UNIT 40000000 // spin iterations per work unit (~1 tick in QEMU)
#define NJOBS 3

static char names[NJOBS] = {'L', 'A', 'B'};
static int prios[NJOBS] = {5, 0, 0};
static int bursts[NJOBS] = {5, 20, 20};

static int base;

// Burn CPU; print the job's letter after each unit. Returns the tick
// (relative to base) at which the FIRST unit of work was completed.
static int
spin(int units, char name)
{
  volatile uint64 x = 0;
  int first = -1;
  for (int u = 0; u < units; u++) {
    for (int i = 0; i < UNIT; i++)
      x += i;
    if (first < 0)
      first = uptime() - base;
    write(1, &name, 1);
  }
  return first;
}

static void
pnum(int v, int width)
{
  int digits = 1;
  for (int t = v; t >= 10; t /= 10)
    digits++;
  for (int i = digits; i < width; i++)
    printf(" ");
  printf("%d", v);
}

static int lfirst[3], lend[3]; // L's first-unit/end tick under each policy

static void
run(int policy, int slot, char *title)
{
  int pids[NJOBS];
  struct schedstat st[NJOBS];
  int first[NJOBS];

  printf("\n=== %s ===\ntimeline: ", title);
  int old = setsched(policy);
  setpriority(getpid(), PRIO_HIGHEST); // parent: don't get preempted while forking
  base = uptime();
  for (int j = 0; j < NJOBS; j++) {
    pids[j] = fork();
    if (pids[j] == 0) {
      exit(spin(bursts[j], names[j])); // exit status = tick of 1st unit
    }
    setpriority(pids[j], prios[j]); // set before the child ever runs
  }
  for (int k = 0; k < NJOBS; k++) {
    struct schedstat s;
    int status;
    int pid = waitx(&status, &s);
    for (int j = 0; j < NJOBS; j++)
      if (pids[j] == pid) {
        st[j] = s;
        first[j] = status;
      }
  }
  setsched(old);
  setpriority(getpid(), PRIO_DEFAULT);

  printf("\njob prio burst | 1st unit done   end | turn  wait\n");
  for (int j = 0; j < NJOBS; j++) {
    int end = st[j].etime - base;
    int turn = st[j].etime - st[j].ctime;
    int wait = turn - st[j].rtime;
    printf(" %c ", names[j]);
    pnum(prios[j], 4); pnum(bursts[j], 6); printf(" |");
    pnum(first[j], 14); pnum(end, 6); printf(" |");
    pnum(turn, 5); pnum(wait < 0 ? 0 : wait, 6);
    printf("\n");
  }
  lfirst[slot] = first[0];
  lend[slot] = st[0].etime - base;
}

int
main(void)
{
  printf("priotest: L (prio 5, burst 5) arrives first, then A and B (prio 0, burst 20)\n");
  printf("priority 0 = highest; aging: +1 level per tick spent waiting\n");
  run(SCHED_RR, 0, "RR (xv6 default, ignores priority)");
  run(SCHED_PRIO, 1, "PRIORITY (no aging)");
  run(SCHED_AGING, 2, "PRIORITY + AGING");

  printf("\n=== low-priority job L (ticks) ===\n");
  printf("                   1st unit done   finished\n");
  printf("RR                 "); pnum(lfirst[0], 13); pnum(lend[0], 11); printf("\n");
  printf("PRIORITY           "); pnum(lfirst[1], 13); pnum(lend[1], 11);
  printf("   <- starved until A and B finish\n");
  printf("PRIORITY + AGING   "); pnum(lfirst[2], 13); pnum(lend[2], 11); printf("\n");
  exit(0);
}
