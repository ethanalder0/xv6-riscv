# Topic 2 — Memory / Caching: Buffer Cache Replacement, LRU → FIFO

**Demo:** `.\xv6.ps1 demo bcache` (or type `bcachetest` inside xv6)

## 1. What changed, in one paragraph

xv6 keeps copies of recently used disk blocks in RAM, in the **buffer cache**
(`kernel/bio.c`). It has only `NBUF` = 30 slots, so when a block that isn't
cached is needed, one cached block must be thrown out. That's a **replacement
policy**, the same problem as page replacement in virtual memory. xv6 uses
**LRU (Least Recently Used)**. I added **FIFO (First-In First-Out)**: throw out
the block that was *loaded* earliest, no matter how often it has been used since.
A new system call, `bcachectl()`, switches between them at runtime and returns
hit/miss counters, so both policies can be measured on identical workloads in
one boot.

## 2. How xv6's buffer cache works (unmodified)

- Each `struct buf` (`kernel/buf.h`) holds one 1024-byte disk block, plus
  `dev`/`blockno` (which block), `valid` (does `data` hold the disk contents?),
  `refcnt` (how many users have it right now) and `prev`/`next` pointers.
- All 30 bufs sit on one **circular doubly linked list** with a dummy `head`.
  The list *order* is the replacement policy: `head.next` is the "keep" end,
  `head.prev` is the "evict first" end.
- **`bread(dev, blockno)`** → `bget()`:
  1. Scan the list for a buf already holding that block (a cache **hit**).
  2. If none, walk **backwards from `head.prev`** and recycle the first buf with
     `refcnt == 0` (in use bufs can't be evicted). Then `bread` reads the block
     from disk with `virtio_disk_rw()` (a **miss**).
- **`brelse(b)`**: when the last user releases a buf (`refcnt` → 0), xv6 moves it
  to the **front** (`head.next`). That one line is what makes the list ordered
  by *last use* and turns the backward scan into LRU.

## 3. Files modified and why

| File | Change |
|---|---|
| `kernel/bcache.h` (new) | `BCACHE_LRU`/`BCACHE_FIFO`, `struct bcstat` (hits, misses) |
| `kernel/bio.c` | `policy`, `hits`, `misses` in `bcache`; `move_to_front()` helper; `bget()` moves a newly *loaded* buf to the front under FIFO; `brelse()` moves to the front **only** under LRU; `bread()` counts hits/misses; `bcache_setpolicy()`, `bcache_getstats()` |
| `kernel/sysproc.c`, `syscall.[ch]`, `user/usys.pl`, `user/user.h`, `kernel/defs.h` | `bcachectl(policy, &stats)` system call (#27) |
| `user/bcachetest.c` (new) | Workloads + measurement |

## 4. How FIFO works at a low level

The trick is that **both policies evict from the same end of the same list**.
The only difference is *when a buf moves to the front*:

| Event | LRU (xv6) | FIFO (new) |
|---|---|---|
| Block loaded into a recycled buf (miss) | no move | **move to front** in `bget()` |
| Buf released after use (`brelse`) | **move to front** | no move |

So under LRU the list is sorted by *time of last use*, and under FIFO by *time
of arrival*: it's a queue. A hot block that's used constantly keeps going back to
the front under LRU, but under FIFO it drifts toward the back as 30 newer
blocks arrive and is evicted even though it was used a moment ago.

```c
// bget(): recycling a buf for a block that isn't cached
for (b = bcache.head.prev; b != &bcache.head; b = b->prev) {   // back to front
  if (b->refcnt == 0) {
    b->dev = dev; b->blockno = blockno; b->valid = 0; b->refcnt = 1;
    if (bcache.policy == BCACHE_FIFO)
      move_to_front(b);          // newest arrival joins the queue's tail
    ...
// brelse():
if (b->refcnt == 0 && bcache.policy == BCACHE_LRU)
  move_to_front(b);              // only LRU cares about *use*
```

All list changes happen under `bcache.lock` (a spinlock). The buf's own sleep
lock (`b->lock`) is separate: it protects the *data* while a process uses it.

**Measuring:** `bread()` increments `misses` when `b->valid == 0` (it has to call
`virtio_disk_rw()`) and `hits` otherwise. `bcachectl(policy, 0)` switches the
policy, zeroes the counters and sets `valid = 0` on every unused buf. That empties
the cache, so each test starts cold. This is safe because an unused buf is
always clean: the log layer pins dirty bufs (`bpin` → `refcnt > 0`) until it has
written them home.

## 5. The test: `bcachetest`

It creates three files, then runs each workload once per policy, starting cold
every time:

- **hotcold:** 30 rounds of re-reading a 16-block "hot" file, then reading 6
  never-seen-before blocks of a big "cold" file. This is like a program that
  keeps using its working set while also streaming through data once.
- **loop:** reading a 40-block file start to finish 3 times. The loop is bigger
  than the 30-block cache.

## 6. Results (`results/bcache.txt`)

| workload | LRU hits / disk reads | FIFO hits / disk reads |
|---|---|---|
| hotcold | 1679 / **200** (89.4%) | 1380 / **499** (73.4%) |
| loop | 173 / 127 (57.7%) | 170 / 130 (56.7%) |

**hotcold:** FIFO does **2.5× as many disk reads**. Under LRU, the 16 hot blocks
(plus directory, inode and indirect blocks) are reused every round. Between two
uses of a hot block only ~24 other blocks are touched, which is less than 30, so it
is never the least recently used, and the only misses are the 180 cold blocks plus
the first load of everything. Under FIFO a hot block's position doesn't change
when it's used, so after enough cold blocks arrive it reaches the back of the
queue and is evicted, then has to be read from disk again on the next round.
*LRU's advantage comes from not evicting blocks that are still in use.*

**loop:** the two are essentially the same. Every one of the 120 data-block
reads misses under *both* policies: when the loop is larger than the cache, the
block evicted is always the one needed soonest. This is LRU's known worst case
(sequential scans). The hits counted here are the file's indirect block and the
directory/inode blocks, which stay cached. **LRU isn't always better**: it only
helps when the workload has locality.

(Belady's anomaly, where FIFO gets *more* misses with *more* memory, is a
property of FIFO too. You could show it by changing `NBUF` in `kernel/param.h`.)

## 7. Talking points for the video

1. Show `struct buf` and the linked list; explain head.next = keep, head.prev = evict.
2. Show `bget()`'s two loops (hit scan, backward recycle scan) and `brelse()`'s move-to-front.
3. Show the two `move_to_front()` call sites and the table above: that's the whole policy difference.
4. Run `bcachetest`; explain hotcold (locality → LRU wins) and loop (no locality → tie).
