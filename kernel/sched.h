// Scheduling policies and per-process timing statistics.
// Shared by the kernel and user programs (like stat.h).

#define SCHED_RR   0   // xv6 default: round robin, preempted on every timer tick
#define SCHED_FCFS 1   // first-come first-served, non-preemptive
#define SCHED_PRIO 2   // preemptive priority (can starve low-priority processes)
#define SCHED_AGING 3  // preemptive priority + aging (prevents starvation)

// Priorities: 0 is the HIGHEST priority, PRIO_LOWEST the lowest
// (same convention as the textbook / Unix nice values).
#define PRIO_HIGHEST 0
#define PRIO_LOWEST  20
#define PRIO_DEFAULT 10
#define AGE_TICKS    1  // SCHED_AGING: +1 priority level per tick spent waiting

// Filled in by the waitx() system call for a child that has exited.
// All times are in timer ticks (1 tick ~= 0.1 s in QEMU).
struct schedstat {
  int pid;
  uint ctime;   // tick when the process was created (arrival)
  uint stime;   // tick when it was first given a CPU
  uint etime;   // tick when it exited
  uint rtime;   // ticks it actually spent RUNNING
};
