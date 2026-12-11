# Exploring xv6 — OS modifications

A fork of [mit-pdos/xv6-riscv](https://github.com/mit-pdos/xv6-riscv) with four
changes to its default behavior. Each comes with a demo program that compares
it with the original. (The original xv6 README is in `README`.)

## Topics

| # | Course topic | Modification | Demo | Write-up | Video |
|---|---|---|---|---|---|
| 1 | CPU scheduling | Round Robin → non-preemptive **FCFS** | `schedtest` | [docs/01-fcfs-scheduler.md](docs/01-fcfs-scheduler.md) | [video](videos/1-fcfs-scheduling.mp4) |
| 2 | Memory / caching | Buffer cache replacement **LRU → FIFO** | `bcachetest` | [docs/02-buffer-cache-fifo.md](docs/02-buffer-cache-fifo.md) | [video](videos/2-buffer-cache-lru-fifo.mp4) |
| 3 | Deadlock | Resource manager with the **Banker's algorithm** (vs no avoidance) | `bankertest` | [docs/03-bankers-algorithm.md](docs/03-bankers-algorithm.md) | [video](videos/3-bankers-algorithm.mp4) |
| 4 | Starvation | **Priority scheduling + aging** | `priotest` | [docs/04-priority-aging.md](docs/04-priority-aging.md) | [video](videos/4-priority-aging.mp4) |

Each policy can be switched at runtime by a system call, so the original and
the modified behavior are compared in the same boot on the same workload:

| New system call | Purpose |
|---|---|
| `setsched(policy)` | 0 = RR (original), 1 = FCFS, 2 = priority, 3 = priority + aging |
| `waitx(&status, &stats)` | `wait()` plus the child's creation/start/exit/CPU ticks |
| `setpriority(pid, prio)` | 0 = highest … 20 = lowest (default 10) |
| `bcachectl(policy, &stats)` | 0 = LRU (original), 1 = FIFO; hit/miss counters |
| `bank(op, vec)` | claim / request / release resources; mode = no avoidance or Banker's |

## Demonstration videos

One video per topic, stored in [`videos/`](videos/):

1. [FCFS scheduling](videos/1-fcfs-scheduling.mp4)
2. [Buffer cache: LRU vs FIFO](videos/2-buffer-cache-lru-fifo.mp4)
3. [Banker's algorithm](videos/3-bankers-algorithm.mp4)
4. [Priority scheduling with aging](videos/4-priority-aging.mp4)

## Running it (Windows + Docker Desktop)

The `Dockerfile` provides Ubuntu 24.04 with the RISC-V cross compiler and
QEMU 8.2 (xv6 needs QEMU ≥ 7.2). Run these in PowerShell from this folder:

```powershell
.\xv6.ps1 setup              # build the xv6-env image (once)
.\xv6.ps1 demo fcfs          # topic 1: prints results, saves results\fcfs.txt
.\xv6.ps1 demo bcache        # topic 2
.\xv6.ps1 demo banker        # topic 3
.\xv6.ps1 demo priority      # topic 4
.\xv6.ps1 demo all           # all four

.\xv6.ps1 qemu               # boot xv6 yourself (1 CPU). Quit: Ctrl-a then x
.\xv6.ps1 qemu -Sched FCFS   # boot with FCFS (or PRIO / AGING) as the default
.\xv6.ps1 qemu -Cpus 3       # more CPUs
```

Inside xv6 you can then type `schedtest`, `bcachetest`, `bankertest` or
`priotest` yourself. Variants: `schedtest trace 8 2 2`, `schedtest both 5 5 5 30`,
`bankertest classic`, `bankertest textbook`, `bcachetest <hot> <cold-per-round>`.

On Linux/macOS with the toolchain installed: `make qemu CPUS=1 SCHED=FCFS`.

## Regression tests

xv6's own `usertests -q` passes under RR and under priority + aging
(`results/usertests_*`). Under FCFS, everything passes except `preempt`, which
checks that the kernel preempts infinite loops. Non-preemptive FCFS deliberately
doesn't, so that test is skipped there (see topic 1's write-up).
