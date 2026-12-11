// bcachetest: compare xv6's LRU buffer cache with FIFO replacement.
//
//   bcachetest          run both workloads under LRU and FIFO, print a comparison
//
// The buffer cache holds NBUF (30) disk blocks in memory. Two read-only
// workloads are run twice, once per policy, each time starting from an
// empty (invalidated) cache. bcachectl() switches the policy and returns
// the kernel's hit/miss counters.
//
//  hotcold: every round re-reads a small "hot" file (16 blocks) and then
//           reads the next 6 never-seen-before blocks of a big "cold" file.
//           LRU keeps the hot blocks because they keep being used; FIFO
//           throws them out once they become the oldest arrivals.
//  loop:    reads a 40-block file start to finish 3 times. The loop is bigger
//           than the cache, so both policies always evict the block that is
//           needed next: 0 hits on data blocks for both (LRU's worst case).

#include "kernel/types.h"
#include "kernel/fcntl.h"
#include "kernel/bcache.h"
#include "user/user.h"

#define BS 1024           // BSIZE
#define ROUNDS 30
static int HOTBLOCKS = 16; // size of the hot file (bcachetest [hot] [coldper])
static int COLDPER = 6;   // cold blocks read per round
#define LOOPBLOCKS 40
#define LOOPS 3

static char buf[BS];

static void
mkfile(char *name, int nblocks)
{
  unlink(name);
  int fd = open(name, O_CREATE | O_WRONLY);
  if (fd < 0) {
    printf("bcachetest: cannot create %s\n", name);
    exit(1);
  }
  for (int i = 0; i < nblocks; i++) {
    memset(buf, 'a' + (i % 26), BS);
    if (write(fd, buf, BS) != BS) {
      printf("bcachetest: write %s failed\n", name);
      exit(1);
    }
  }
  close(fd);
}

static void
readblocks(int fd, int n)
{
  for (int i = 0; i < n; i++)
    if (read(fd, buf, BS) != BS) {
      printf("bcachetest: short read\n");
      exit(1);
    }
}

static void
hotcold(void)
{
  int cold = open("bc_cold", O_RDONLY);
  for (int r = 0; r < ROUNDS; r++) {
    int hot = open("bc_hot", O_RDONLY);
    readblocks(hot, HOTBLOCKS);
    close(hot);
    readblocks(cold, COLDPER);
  }
  close(cold);
}

static void
loop(void)
{
  for (int r = 0; r < LOOPS; r++) {
    int fd = open("bc_loop", O_RDONLY);
    readblocks(fd, LOOPBLOCKS);
    close(fd);
  }
}

// run workload under policy, return stats
static struct bcstat
measure(int policy, void (*work)(void))
{
  struct bcstat st;
  bcachectl(policy, 0); // set policy, zero counters, empty the cache
  work();
  bcachectl(-1, &st);   // read counters
  return st;
}

static void
pct(uint hits, uint misses)
{
  uint total = hits + misses;
  uint p = total ? (hits * 1000 + total / 2) / total : 0; // tenths of a percent
  printf("%d.%d%%", p / 10, p % 10);
}

static void
row(char *name, struct bcstat *st)
{
  printf("  %s  hits %d  misses (disk reads) %d  hit rate ", name, st->hits, st->misses);
  pct(st->hits, st->misses);
  printf("\n");
}

int
main(int argc, char *argv[])
{
  struct bcstat st;
  if (argc > 1)
    HOTBLOCKS = atoi(argv[1]);
  if (argc > 2)
    COLDPER = atoi(argv[2]);
  bcachectl(-1, &st);
  int orig = st.policy;

  printf("bcachetest: buffer cache has %d blocks\n", st.nbuf);
  printf("creating test files...\n");
  mkfile("bc_hot", HOTBLOCKS);
  mkfile("bc_cold", ROUNDS * COLDPER);
  mkfile("bc_loop", LOOPBLOCKS);

  printf("\n[hotcold] %d rounds: re-read %d-block hot file, then %d new cold blocks\n",
         ROUNDS, HOTBLOCKS, COLDPER);
  struct bcstat h_lru = measure(BCACHE_LRU, hotcold);
  struct bcstat h_fifo = measure(BCACHE_FIFO, hotcold);
  row("LRU (xv6 default)", &h_lru);
  row("FIFO             ", &h_fifo);

  printf("\n[loop] read a %d-block file %d times (bigger than the cache)\n",
         LOOPBLOCKS, LOOPS);
  struct bcstat l_lru = measure(BCACHE_LRU, loop);
  struct bcstat l_fifo = measure(BCACHE_FIFO, loop);
  row("LRU (xv6 default)", &l_lru);
  row("FIFO             ", &l_fifo);
  printf("  (all %d data-block reads miss under both; the hits are the file's\n"
         "   indirect block and directory/inode blocks, which stay cached)\n",
         LOOPBLOCKS * LOOPS);

  bcachectl(orig, 0);
  unlink("bc_hot");
  unlink("bc_cold");
  unlink("bc_loop");
  exit(0);
}
