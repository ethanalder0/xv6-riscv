// schedtest: compare xv6's default Round Robin scheduler with FCFS.
//
//   schedtest                 run the workload under RR, then FCFS, and compare
//   schedtest rr              run it under RR only
//   schedtest fcfs            run it under FCFS only
//   schedtest trace           visual timeline: each job prints its letter as it runs
//   schedtest both 30 5 5 5   custom CPU bursts (work units, ~1 tick each)
//
// Every job is a CPU-bound child process created with fork() in order
// A, B, C, ... (so A "arrives" first). The parent collects each child with
// waitx(), which returns the kernel's per-process timing (struct schedstat).
// Run xv6 with one CPU (make qemu CPUS=1) for the clearest results.

#include "kernel/types.h"
#include "kernel/sched.h"
#include "user/user.h"

#define MAXJOBS 10
#define UNIT 40000000 // spin-loop iterations per work unit (~1 tick in QEMU)

static int default_bursts[] = {30, 5, 5, 5}; // long job first: convoy effect
static int bursts[MAXJOBS];
static int njobs;

struct result {
  char name;
  int burst;
  struct schedstat st;
  int order; // completion order, 1 = finished first
};

static struct result res[2][MAXJOBS];
static int avg_resp[2], avg_turn[2], avg_wait[2]; // x10, for one decimal

// Burn CPU without making system calls (so the process never blocks).
// If trace is set, print the job's letter once per unit of work.
static void
spin(int units, char name, int trace)
{
  volatile uint64 x = 0;
  for (int u = 0; u < units; u++) {
    for (int i = 0; i < UNIT; i++)
      x += i;
    if (trace)
      write(1, &name, 1);
  }
}

// xv6's printf has no field widths, so pad numbers by hand.
static void
pnum(int v, int width)
{
  int digits = 1;
  for (int t = v < 0 ? -v : v; t >= 10; t /= 10)
    digits++;
  if (v < 0)
    digits++;
  for (int i = digits; i < width; i++)
    printf(" ");
  printf("%d", v);
}

static void
print10(int v, int width) // print v/10 with one decimal place
{
  pnum(v / 10, width - 2);
  printf(".%d", v % 10);
}

static char *
pname(int policy)
{
  return policy == SCHED_FCFS ? "FCFS" : "RR (xv6 default)";
}

// Run all jobs under one policy and fill res[slot].
static void
run(int policy, int slot, int trace)
{
  int old = setsched(policy);
  if (old < 0) {
    printf("schedtest: setsched failed\n");
    exit(1);
  }

  printf("\n=== %s ===\n", pname(policy));
  if (trace)
    printf("timeline: ");

  int base = uptime();
  int pids[MAXJOBS];

  for (int j = 0; j < njobs; j++) {
    int pid = fork();
    if (pid < 0) {
      printf("schedtest: fork failed\n");
      exit(1);
    }
    if (pid == 0) {
      spin(bursts[j], 'A' + j, trace);
      exit(0);
    }
    pids[j] = pid;
  }

  // Collect children in the order they finish.
  for (int done = 1; done <= njobs; done++) {
    struct schedstat st;
    int status;
    int pid = waitx(&status, &st);
    for (int j = 0; j < njobs; j++) {
      if (pids[j] == pid) {
        res[slot][j].name = 'A' + j;
        res[slot][j].burst = bursts[j];
        res[slot][j].st = st;
        res[slot][j].order = done;
      }
    }
  }
  setsched(old);
  if (trace)
    printf("\n");

  printf("job  pid burst | arrive start   end |  resp  turn  wait   cpu | done#\n");
  int sr = 0, stt = 0, sw = 0;
  for (int j = 0; j < njobs; j++) {
    struct result *r = &res[slot][j];
    int arrive = r->st.ctime - base;
    int start = r->st.stime - base;
    int end = r->st.etime - base;
    int resp = r->st.stime - r->st.ctime;     // waited before first run
    int turn = r->st.etime - r->st.ctime;     // arrival -> exit
    int wait = turn - r->st.rtime;            // time spent RUNNABLE, not running
    if (wait < 0)
      wait = 0;
    sr += resp; stt += turn; sw += wait;
    printf(" %c ", r->name);
    pnum(r->st.pid, 5); pnum(r->burst, 6); printf(" |");
    pnum(arrive, 7); pnum(start, 6); pnum(end, 6); printf(" |");
    pnum(resp, 6); pnum(turn, 6); pnum(wait, 6); pnum(r->st.rtime, 6);
    printf(" |"); pnum(r->order, 6); printf("\n");
  }
  avg_resp[slot] = sr * 10 / njobs;
  avg_turn[slot] = stt * 10 / njobs;
  avg_wait[slot] = sw * 10 / njobs;
  printf("average response "); print10(avg_resp[slot], 1);
  printf("  turnaround "); print10(avg_turn[slot], 1);
  printf("  waiting "); print10(avg_wait[slot], 1);
  printf(" (ticks)\n");

  printf("completion order: ");
  for (int k = 1; k <= njobs; k++)
    for (int j = 0; j < njobs; j++)
      if (res[slot][j].order == k)
        printf("%c ", res[slot][j].name);
  printf("\n");
}

int
main(int argc, char *argv[])
{
  int do_rr = 1, do_fcfs = 1, trace = 0;
  int a = 1;

  if (argc > 1) {
    if (strcmp(argv[1], "rr") == 0) { do_fcfs = 0; a++; }
    else if (strcmp(argv[1], "fcfs") == 0) { do_rr = 0; a++; }
    else if (strcmp(argv[1], "both") == 0) { a++; }
    else if (strcmp(argv[1], "trace") == 0) { trace = 1; a++; }
  }

  njobs = 0;
  for (; a < argc && njobs < MAXJOBS; a++)
    bursts[njobs++] = atoi(argv[a]);
  if (njobs == 0) {
    njobs = sizeof(default_bursts) / sizeof(default_bursts[0]);
    for (int j = 0; j < njobs; j++)
      bursts[j] = default_bursts[j];
  }

  printf("schedtest: %d CPU-bound jobs, bursts:", njobs);
  for (int j = 0; j < njobs; j++)
    printf(" %c=%d", 'A' + j, bursts[j]);
  printf("\n");

  if (do_rr)
    run(SCHED_RR, 0, trace);
  if (do_fcfs)
    run(SCHED_FCFS, 1, trace);

  if (do_rr && do_fcfs) {
    printf("\n=== comparison (avg ticks) ===\n");
    printf("                RR    FCFS\n");
    printf("response   "); print10(avg_resp[0], 7); print10(avg_resp[1], 8); printf("\n");
    printf("turnaround "); print10(avg_turn[0], 7); print10(avg_turn[1], 8); printf("\n");
    printf("waiting    "); print10(avg_wait[0], 7); print10(avg_wait[1], 8); printf("\n");
  }
  exit(0);
}
