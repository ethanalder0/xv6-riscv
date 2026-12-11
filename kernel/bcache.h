// Buffer cache replacement policies and statistics.
// Shared by the kernel and user programs.

#define BCACHE_LRU  0 // xv6 default: evict the least recently used buffer
#define BCACHE_FIFO 1 // evict the buffer that was loaded earliest

struct bcstat {
  int policy;
  uint hits;   // block reads satisfied from the cache
  uint misses; // block reads that went to the disk
  int nbuf;    // number of buffers in the cache (NBUF)
};
