// Kernel resource manager with optional Banker's-algorithm deadlock
// avoidance. Shared by the kernel and user programs.
//
// User interface: one system call, bank(op, vec), where vec is int[4].

#define NRES 3 // number of resource types (A, B, C)

#define BANK_INIT    0 // vec = {totalA, totalB, totalC, mode}; resets everything
#define BANK_CLAIM   1 // vec = {maxA, maxB, maxC, label}; declare maximum need
#define BANK_REQUEST 2 // vec = {a, b, c, -}; blocks until granted; -1 = deadlock/error
#define BANK_RELEASE 3 // vec = {a, b, c, -}; give resources back

#define BANK_NOAVOID 0 // grant any request that fits in Available (deadlock possible)
#define BANK_BANKER  1 // grant only if the resulting state is SAFE (Banker's algorithm)
