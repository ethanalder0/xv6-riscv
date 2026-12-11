#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"
#include "vm.h"
#include "bank.h"
#include "bcache.h"

uint64
sys_exit(void)
{
  int n;
  argint(0, &n);
  kexit(n);
  return 0; // not reached
}

uint64
sys_getpid(void)
{
  return myproc()->pid;
}

uint64
sys_fork(void)
{
  return kfork();
}

uint64
sys_wait(void)
{
  uint64 p;
  argaddr(0, &p);
  return kwait(p);
}

// int waitx(int *status, struct schedstat *st)
uint64
sys_waitx(void)
{
  uint64 p, st;
  argaddr(0, &p);
  argaddr(1, &st);
  return kwaitx(p, st);
}

// int setsched(int policy): 0 = round robin, 1 = FCFS, 2 = priority,
// 3 = priority + aging. Returns the old policy.
uint64
sys_setsched(void)
{
  int policy;
  argint(0, &policy);
  return setsched(policy);
}

// int setpriority(int pid, int priority): 0 = highest, 20 = lowest.
uint64
sys_setpriority(void)
{
  int pid, prio;
  argint(0, &pid);
  argint(1, &prio);
  return setpriority(pid, prio);
}

// int bank(int op, int vec[4]): Banker's resource manager (see bank.h).
uint64
sys_bank(void)
{
  int op, v[4];
  uint64 addr;
  argint(0, &op);
  argaddr(1, &addr);
  if (copyin(myproc()->pagetable, myproc()->sz, (char *)v, addr, sizeof(v)) < 0)
    return -1;
  return bank_op(op, v);
}

// int bcachectl(int policy, struct bcstat *st)
// policy >= 0: switch buffer cache policy, reset counters, empty the cache.
// st != 0:     copy the current counters out.
uint64
sys_bcachectl(void)
{
  int policy, ret = 0;
  uint64 addr;
  argint(0, &policy);
  argaddr(1, &addr);
  if (policy >= 0 && (ret = bcache_setpolicy(policy)) < 0)
    return -1;
  if (addr != 0) {
    struct bcstat st;
    bcache_getstats(&st);
    if (copyout(myproc()->pagetable, myproc()->sz, addr, (char *)&st, sizeof(st)) < 0)
      return -1;
  }
  return ret;
}

uint64
sys_sbrk(void)
{
  uint64 addr;
  int t;
  int n;

  argint(0, &n);
  argint(1, &t);
  addr = myproc()->sz;

  if (t == SBRK_EAGER || n < 0) {
    if (growproc(n) < 0) {
      return -1;
    }
  } else {
    // Lazily allocate memory for this process: increase its memory
    // size but don't allocate memory. If the processes uses the
    // memory, vmfault() will allocate it.
    if (addr + n < addr)
      return -1;
    if (addr + n > TRAPFRAME)
      return -1;
    myproc()->sz += n;
  }
  return addr;
}

uint64
sys_pause(void)
{
  int n;
  uint ticks0;

  argint(0, &n);
  if (n < 0)
    n = 0;
  acquire(&tickslock);
  ticks0 = ticks;
  while (ticks - ticks0 < n) {
    if (killed(myproc())) {
      release(&tickslock);
      return -1;
    }
    sleep_prepare(&ticks);
    release(&tickslock);
    sleep();
    acquire(&tickslock);
  }
  release(&tickslock);
  return 0;
}

uint64
sys_kill(void)
{
  int pid;

  argint(0, &pid);
  return kkill(pid);
}

// return how many clock tick interrupts have occurred
// since start.
uint64
sys_uptime(void)
{
  uint xticks;

  acquire(&tickslock);
  xticks = ticks;
  release(&tickslock);
  return xticks;
}
