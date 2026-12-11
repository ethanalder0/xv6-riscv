// Buffer cache.
//
// The buffer cache is a linked list of buf structures holding
// cached copies of disk block contents.  Caching disk blocks
// in memory reduces the number of disk reads and also provides
// a synchronization point for disk blocks used by multiple processes.
//
// Interface:
// * To get a buffer for a particular disk block, call bread.
// * After changing buffer data, call bwrite to write it to disk.
// * When done with the buffer, call brelse.
// * Do not use the buffer after calling brelse.
// * Only one process at a time can use a buffer,
//     so do not keep them longer than necessary.

#include "types.h"
#include "param.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "riscv.h"
#include "defs.h"
#include "fs.h"
#include "buf.h"
#include "bcache.h"

struct {
  struct spinlock lock;
  struct buf buf[NBUF];

  // Linked list of all buffers, through prev/next.
  // Sorted by how recently the buffer was used.
  // head.next is most recent, head.prev is least.
  struct buf head;

  // Replacement policy (BCACHE_LRU = xv6 default, BCACHE_FIFO) and
  // statistics, all protected by bcache.lock.
  int policy;
  uint hits;   // bread() found valid data in the cache
  uint misses; // bread() had to read the block from disk
} bcache;

// Unlink b from the list and insert it at the front (head.next).
// Caller holds bcache.lock.
static void
move_to_front(struct buf *b)
{
  b->next->prev = b->prev;
  b->prev->next = b->next;
  b->next = bcache.head.next;
  b->prev = &bcache.head;
  bcache.head.next->prev = b;
  bcache.head.next = b;
}

void
binit(void)
{
  struct buf *b;

  initlock(&bcache.lock, "bcache");

  // Create linked list of buffers
  bcache.head.prev = &bcache.head;
  bcache.head.next = &bcache.head;
  for (b = bcache.buf; b < bcache.buf + NBUF; b++) {
    b->next = bcache.head.next;
    b->prev = &bcache.head;
    initsleeplock(&b->lock, "buffer");
    bcache.head.next->prev = b;
    bcache.head.next = b;
  }
}

// Look through buffer cache for block on device dev.
// If not found, allocate a buffer.
// In either case, return locked buffer.
static struct buf *
bget(uint dev, uint blockno)
{
  struct buf *b;

  acquire(&bcache.lock);

  // Is the block already cached?
  for (b = bcache.head.next; b != &bcache.head; b = b->next) {
    if (b->dev == dev && b->blockno == blockno) {
      b->refcnt++;
      release(&bcache.lock);
      acquiresleep(&b->lock);
      return b;
    }
  }

  // Not cached.
  // Recycle the unused buffer closest to the back of the list.
  //   LRU:  the list is ordered by last use, so that is the least
  //         recently USED buffer (xv6 default).
  //   FIFO: the list is ordered by load time, so that is the buffer
  //         that was LOADED longest ago, however often it is used.
  for (b = bcache.head.prev; b != &bcache.head; b = b->prev) {
    if (b->refcnt == 0) {
      b->dev = dev;
      b->blockno = blockno;
      b->valid = 0;
      b->refcnt = 1;
      if (bcache.policy == BCACHE_FIFO)
        move_to_front(b); // newest arrival goes to the front of the queue
      release(&bcache.lock);
      acquiresleep(&b->lock);
      return b;
    }
  }
  panic("bget: no buffers");
}

// Return a locked buf with the contents of the indicated block.
struct buf *
bread(uint dev, uint blockno)
{
  struct buf *b;

  b = bget(dev, blockno);
  // (counters updated without bcache.lock: harmless races, stats only)
  if (!b->valid) {
    bcache.misses++;
    virtio_disk_rw(b, 0);
    b->valid = 1;
  } else {
    bcache.hits++;
  }
  return b;
}

// Write b's contents to disk.  Must be locked.
// Only the log calls bwrite.
void
bwrite(struct buf *b)
{
  if (!holdingsleep(&b->lock))
    panic("bwrite");
  virtio_disk_rw(b, 1);
}

// Release a locked buffer.
// Move to the head of the most-recently-used list.
void
brelse(struct buf *b)
{
  if (!holdingsleep(&b->lock))
    panic("brelse");

  releasesleep(&b->lock);

  acquire(&bcache.lock);
  b->refcnt--;
  if (b->refcnt == 0 && bcache.policy == BCACHE_LRU) {
    // no one is waiting for it: mark it most recently used.
    // (FIFO skips this: using a block does not change its queue position.)
    move_to_front(b);
  }

  release(&bcache.lock);
}

void
bpin(struct buf *b)
{
  acquire(&bcache.lock);
  b->refcnt++;
  release(&bcache.lock);
}

void
bunpin(struct buf *b)
{
  acquire(&bcache.lock);
  b->refcnt--;
  release(&bcache.lock);
}

// bcachectl() system call backend.
// If policy >= 0: switch policy, zero the counters, and invalidate every
// unused buffer so the next test starts with a cold cache.
// If st != 0: copy the counters out (done by the caller in sysfile/sysproc).
int
bcache_setpolicy(int policy)
{
  struct buf *b;

  if (policy != BCACHE_LRU && policy != BCACHE_FIFO)
    return -1;
  acquire(&bcache.lock);
  int old = bcache.policy;
  bcache.policy = policy;
  bcache.hits = bcache.misses = 0;
  for (b = bcache.buf; b < bcache.buf + NBUF; b++)
    if (b->refcnt == 0)
      b->valid = 0; // unused buffers are clean (the log unpins after install)
  release(&bcache.lock);
  return old;
}

void
bcache_getstats(struct bcstat *st)
{
  acquire(&bcache.lock);
  st->policy = bcache.policy;
  st->hits = bcache.hits;
  st->misses = bcache.misses;
  st->nbuf = NBUF;
  release(&bcache.lock);
}
