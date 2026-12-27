/* Blocks of up to 64 KiB.  Included by hymalloc.c.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later

   A slab is a chunk of malloc.c that starts at a multiple of 64 KiB and
   holds blocks of one size.  Its description, with one bit for each block
   that is free, is kept outside, where the program does not write.  A table
   tells for each 64 KiB of the address space whether they belong to a slab,
   to which one, and what the size of its blocks is.

   Each thread has at most two packs of blocks of each size.  A pack is an
   array of pointers, so that neither malloc nor free touches the block.  When
   both are empty or both are full, the thread exchanges one of them for a full
   or an empty one with a bin.  This takes the lock of the bin for the time of
   a few assignments, however many blocks a pack has.  Blocks are taken from
   slabs only when the bin has no full pack or the thread has not taken many
   yet, and from the bins of other parts only when a new slab would be needed.
   They go back to their slabs when it has enough full packs, when nobody
   has needed them for some time, or when a thread needs memory for blocks of
   another size.  How many packs are enough, and for how long they may be
   unused, is learned.

   A part is a set of bins, one for each size.  There are as many parts as
   CPUs that the program can use, and each thread uses the part with the fewest
   threads.  A slab belongs to the bin that it was made for.  A full pack goes
   to the bin of its first block, so that memory that one thread allocates and
   another one frees comes back to the first.

   No lock of this file is held while another lock is taken, except by
   fork.  */

_Static_assert (sizeof (void *) == 8 && MALLOC_ALIGNMENT == 16
		&& CHUNK_HDR_SZ == 16, "small.c needs 64-bit pointers");

/* What is fixed here, rather than learned.  The comment of each value starts
   with TO LEARN and tells where it is from, what can be different on another
   machine, and what a program could learn it from.  The counts of instructions
   are from arm64.  Search for TO LEARN in malloc.c and arena.c too.  */

/* TO LEARN: the largest block.  An estimate: a slab for blocks of 128 KiB
   would have 2 MiB, much for a small program.  Larger blocks take the way
   through malloc.c, which needs about 10 times as many instructions for a
   malloc: 430 instead of 37, computed from counts of a load that has both.
   The same on all machines.  From: how often a program allocates each size
   above it.  */
#define SMALL_MAX 65536UL

/* TO LEARN: not possible, since small_round computes the size with shifts.
   16 to 128 in steps of 16, then 8 sizes between a power of 2 and the next,
   so that at most 15 bytes or 1/8 of the bytes asked for are wasted.
   SMALL_PIECE is in malloc.c.  */
#define SMALL_CLASSES 80

/* TO LEARN: bytes of blocks in a pack, but not more blocks than
   SMALL_PACK_MAX and not fewer than SMALL_PACK_MIN.  An estimate, so that a
   thread rarely needs a lock.  Two packs of each size that a thread uses can
   stay unused, so that it is much on a machine with little memory or many
   threads.  From: how often the thread exchanges packs of this size, and how
   long they are not used.  */
#define SMALL_PACK_BYTES 65536UL

/* TO LEARN: see SMALL_PACK_BYTES.  An estimate, so that a pack has 1 KiB.  To
   fill it from slabs takes about 1500 instructions if memory is freed in random
   order.  malloc does that if the bin has no full pack.  */
#define SMALL_PACK_MAX 126

/* TO LEARN: see SMALL_PACK_BYTES.  An estimate: with fewer blocks, every few
   calls would take the slow way.  More of them are much memory: 4 blocks of 64
   KiB are 256 KiB, and a thread can have two packs.  */
#define SMALL_PACK_MIN 4

/* TO LEARN: not needed.  Memory for packs, the table and so on is mapped in
   these.  The rest of one that is too small for what comes next is lost, but
   that is address space, not memory.  A multiple of all page sizes.  */
#define SMALL_META_BYTES (512UL << 10)

/* TO LEARN: free chunks of about the same size to look at for a slab if the
   release of idle memory is turned off.  An estimate: more find a hole more
   often, but take longer.  From: at which try one was found.  */
#define SMALL_TRIES 16

/* TO LEARN: blocks that a thread takes from a bin at first.  Then it is twice
   as many each time, so that this is learning already.  Only the start is an
   estimate.  */
#define SMALL_FIRST 4

/* TO LEARN: slabs to take blocks from at once, and bins of other parts to look
   at.  An estimate, to limit the time for which the bin is locked and that of
   one malloc.  Each can be a cache miss, which takes longer on a machine with
   slow memory.  From: the time that one takes.  */
#define SMALL_SLABS 8

/* TO LEARN: blocks that one call puts back into their slabs.  From counts with
   16, 24, 32, 64 and 126: with 24, a free that does so needs 2000 to 2700
   instructions, instead of 8000 to 8700 with 126, and the mean of malloc and
   free in a program in which many do so is 3% higher.  What
   it takes on another machine depends on the cache misses, which were not
   counted.  From: the time per block, and per call.  */
#define SMALL_RETURN 24

/* TO LEARN: how often to look at a locked bin before sleeping.  An estimate
   of the 1 us for which one is locked at most, except by malloc_trim.
   small_pause takes from about 10 to 140 cycles, depending on the processor,
   so that this is another time on each.  From: how long a thread has waited
   before the bin was unlocked.  */
#define SMALL_SPINS 100

/* TO LEARN: the longest time in ms between two looks for idle memory if the
   last ones found nothing to do.  Up to this, it is learned: twice as long each
   time.  An estimate: 1/1024 of the time for which uses are remembered, 58 ms.
   Each third look is at one arena, so that a program with 100 of them of which
   one thread still frees may begin to give the memory of the last one back
   about 20 s later than with a look at each step of the clock; one that had 8
   threads gave it back as soon.  A look that finds nothing takes 0.15 to 1.6
   us at one bin or arena, measured on x86-64 and arm64 processors with a clock
   with steps of 1 ms.  With one look for each step, these were about half of
   the slowest 1 in 10000 frees of a busy thread there; it is less if the steps
   are longer, as the system chooses them, up to 10 ms.  From: how much idle
   memory a look finds, and for how long it was idle.  */
#define SMALL_REST (LINE_INTERVAL / 1024)

/* TO LEARN: how often a thread reads the clock in such a rest, from which it
   learns how many calls it lets go by without that, up to TRIM_SKIP_MAX.  An
   estimate: with 8, a thread that becomes less busy notices the end of the rest
   after as many calls as it had in up to 1/4 of it.  With several reads for each
   step of 1 ms, 4 in 10 of the slowest 1 in 10000 frees of a busy thread were
   those that read the clock, on x86-64 and arm64 machines; with 8 for each rest,
   the fastest of these 1 in 10000 took up to 20% less time.  If the steps are
   longer, up to 10 ms, it reads the clock about once for each.  From: how long a
   read takes, and how often a thread becomes less busy.  */
#define SMALL_READS 8
_Static_assert (SMALL_REST <= UINT16_MAX, "small_rest");

/* TO LEARN: how many bins with full packs small_relax looks at in one call, if
   none has to go.  There are up to SMALL_CLASSES for each part, and one part for
   each CPU.  With one, by calculation, a thread that is alone needs two minutes
   to see those of 640 bins, and none of them goes before that; with 16, 8 s.  An
   estimate: more take longer, if another CPU has used them last.  With 16, the
   slowest 1 in 10000 frees of a busy thread took as long as with one, on x86-64
   and arm64 machines with 4 CPUs; not measured with more.  From: how long a call
   takes, which small_relax_paid measures.  */
#define SMALL_LOOK 16

/* The table covers 48 bits of address, 2 GiB in each leaf.
   TO LEARN: not possible, since each free shifts by them.  Linux gives a
   program no addresses beyond 48 bits unless it asks for them, on x86-64 and
   arm64 alike.  A leaf has 288 KiB, of which only the pages in use take
   memory.  With leaves of 1 GiB, small_leaves would have 2 MiB, and the system
   could use a huge page for it.  */
#define SMALL_LEAF_SHIFT 31
#define SMALL_LEAF_PIECES (1UL << (SMALL_LEAF_SHIFT - SMALL_PIECE_SHIFT))
#define SMALL_LEAVES (1UL << (48 - SMALL_LEAF_SHIFT))

struct small_kind
{
  uint32_t size;			/* Bytes of a block.  */
  uint32_t inverse;			/* 2^32 / SIZE, rounded up.  */
  uint32_t start;			/* Of the first block in the chunk.  */
  uint16_t blocks;			/* Blocks in a slab.  */
  uint8_t pieces;			/* Size of a slab in SMALL_PIECE.  */
  uint8_t pack;				/* Blocks in a full pack.  */
};
static struct small_kind small_kinds[SMALL_CLASSES];

/* TO LEARN: not needed that a thread has two.  With one, a thread that
   allocates and frees a block when it is empty or full would exchange it each
   time.  */
struct small_pack
{
  struct small_pack *next;		/* In a bin; or, of the pack in use, the
					   other pack of the thread.  */
  void *zero;				/* NULL, where malloc finds no block.  */
  void *mem[];				/* The first one is NULL in the other pack
					   of the thread if that is empty.  */
};

struct small_slab
{
  struct small_bin *bin;
  struct small_slab *next, *prev;	/* In the list of the bin.  */
  mchunkptr chunk;
  uint32_t avail;			/* Free blocks.  */
  uint16_t first;			/* No bit is set in the words before.  */
  uint8_t class;
  uint64_t map[];			/* One bit for each block, set if free.  */
};

struct small_bin
{
  hymalloc_lock_t lock;			/* For all below and for the slabs.  */
  uint32_t full_count;
  struct small_pack *full, *empty;
  struct small_slab *slabs;		/* Slabs with free blocks.  */
  /* A slab without used blocks, which is not in the list, or NULL.
     TO LEARN: one, with 64 KiB to 1 MiB.  An estimate: the smallest number with
     which a program that allocates and frees the last block of a slab again
     and again does not make and delete a slab each time.  From: how soon it is
     used again.  */
  struct small_slab *idle;
  /* This is learned: a bin keeps no full pack at first.  If blocks are put back
     into their slabs because of that and then taken again, it keeps as many
     more.  Packs that nobody has needed for some time go, see small_relax.  */
  size_t keep;				/* Blocks that FULL can have.  */
  size_t returned;			/* Blocks put back since FULL had so many,
					   and not taken again.  */
  uint32_t low;				/* Smallest FULL_COUNT since SINCE.  */
  uint32_t wait;			/* How long to watch that, in ms.  */

  /* From here on, not used by an exchange of packs.  */
  size_t first, last;			/* The bytes from FIRST to LAST that the
					   part has put back are the RETURNED blocks
					   and those of other sizes.  */
  uint64_t since;
  uint64_t idle_since;			/* When small_relax saw IDLE first, or 0.  */
  uint32_t doubt;			/* The next WAIT if packs that have gone
					   turn out to be needed, or 0.  */
  uint32_t going_count;			/* Blocks in GOING.  */
  bool going_spare;			/* GOING was one of the full packs.  */
  uint32_t idle_doubt;			/* As DOUBT, if IDLE has gone.  */
  struct small_pack *going;		/* A pack that is partly full, or NULL: from
					   a thread that has ended, or because
					   nobody has needed it for some time.
					   More and more of its blocks go back
					   unless a thread takes it.  Or threads
					   that share take single blocks.  */
  struct small_slab *old;		/* Descriptions of deleted slabs.  */
  size_t slab_count;
  size_t taken;				/* Blocks that are not in their slabs.  */
/* TO LEARN: not possible while the program is compiled.  64 bytes are a cache
   line on most machines.  With lines of 128 or 256 bytes, bins of two sizes
   share one, which costs time if two threads exchange packs of these sizes at
   the same time.  */
} __attribute__ ((aligned (64)));

/* An exchange of packs uses one cache line.  */
_Static_assert (offsetof (struct small_bin, first) <= 64, "struct small_bin");

struct small_part
{
  struct small_bin bins[SMALL_CLASSES];
  /* These two are atomic.  */
  size_t put;				/* Bytes of the RETURNED blocks of all bins
					   so far.  */
  size_t needed;			/* So many of them were needed for other
					   sizes.  */
  size_t bytes;				/* In slabs now.  */
  /* This is learned: the most that BYTES was since MOST_SINCE, in ms.
     TO LEARN: it starts again after LINE_INTERVAL, which is an estimate, see
     malloc.c: with less, a program that needs much from time to time makes room
     in malloc each time, and with more, one that needs less than before keeps
     too much of other sizes for longer.  From: how often BYTES comes near MOST
     again.  */
  size_t most;
  uint64_t most_since;
  mstate shared;			/* Atomic: the arena for slabs of blocks that
					   threads share, or NULL.  Otherwise each
					   makes the next slab in its own arena, and
					   there is free memory in all of them.  */
  /* Under small_parts_lock.  */
  uint32_t owed;			/* SMALL_OWED of threads that have ended.  */
  unsigned int users;			/* Threads.  */
  uint64_t ended;			/* When the last one ended, in ms, or 0.  */
};

static struct small_part small_part_0;
static struct small_part *small_parts_1;	/* The others.  */
/* TO LEARN: one part for each CPU, so that threads that run at the same time
   rarely wait for each other.  Each part has slabs of its own, so that it is
   more memory on a machine with more CPUs: 100 threads that had used 4 MB each
   kept 576 MiB with 100 parts and 357 with 2.  From: how often threads wait in
   small_lock_wait.  A trial that started with one part and added one if a
   thread had waited 8 times needed 15 instead of 100.  */
static unsigned int small_part_count = 1;
static bool small_spin;			/* There is more than one CPU.  */
static unsigned int small_part_max;		/* CPUs when the program starts,
						   or 0 if not known.  */
static unsigned int small_part_used;		/* Parts that ever had a user.  */
static hymalloc_lock_t small_parts_lock;

static hymalloc_lock_t small_meta_lock;		/* For these.  */
static char *small_meta_pos, *small_meta_end;

struct small_leaf
{
  uintptr_t slab[SMALL_LEAF_PIECES];	/* The slab plus the number of pieces
					   since its start.  */
  uint8_t kind[SMALL_LEAF_PIECES];	/* The class of the slab plus 1, or 0.  */
};

/* A leaf is found by its distance from small_leaf_0, which stays zero, so that
   an address where no slab ever was needs no test.  */
static struct small_leaf small_leaf_0;
static uintptr_t small_leaves[SMALL_LEAVES];

/* The pack in use of a thread for one class.  TOP is after its last block and
   END after the last one that it can have.  */
struct small_slot
{
  void **top, **end;
};
static void *small_no_pack[1];
#define SMALL_NO_PACK (small_no_pack + 1)
static __thread struct small_slot small_slots[SMALL_CLASSES]
  attribute_tls_model_ie
  = { [0 ... SMALL_CLASSES - 1] = { SMALL_NO_PACK, SMALL_NO_PACK } };
static __thread uint8_t small_refills[SMALL_CLASSES] attribute_tls_model_ie;
static __thread struct small_part *small_mine attribute_tls_model_ie;
static __thread uint64_t small_clock attribute_tls_model_ie;
static __thread int small_skips, small_skips_next attribute_tls_model_ie;
static __thread uint64_t small_next attribute_tls_model_ie;	/* When it can call small_relax, in ns.  */
static __thread bool small_more attribute_tls_model_ie;	/* There is more to do.  */
/* These four: see small_release_idle.  */
static __thread uint8_t small_turn attribute_tls_model_ie;
static __thread uint8_t small_quiet attribute_tls_model_ie;	/* Looks that found nothing, up to 2.  */
static __thread uint16_t small_rest attribute_tls_model_ie;	/* Time in ms until the next look.  */
static __thread uint32_t small_looked attribute_tls_model_ie;	/* Time in ms of the last look.  */

/* Bits 3 to 18 of TOP of the packs in use when small_drain_own has looked last.
   A class for which they are still the same is not used, or as good as not.  Not
   all bits, since glibc has little room for such variables of a library that is
   loaded with dlopen.  */
static __thread uint16_t small_seen[SMALL_CLASSES] attribute_tls_model_ie;
#define SMALL_SEEN(top) ((uint16_t) ((uintptr_t) (top) >> 3))
static __thread uint8_t small_bin_next attribute_tls_model_ie;	/* These two: see small_make_room.  */
static __thread uint32_t small_owed attribute_tls_model_ie;
#define SMALL_OWED_NOW 1U	/* In small_owed, which is even otherwise.  */
static __thread bool small_late attribute_tls_model_ie;	/* Room is still to be made for the last slab.  */
static __thread uint16_t small_part_next attribute_tls_model_ie;	/* See small_other_part.  */
static __thread uint64_t small_clock_own attribute_tls_model_ie;
static __thread unsigned int small_own_next attribute_tls_model_ie;

static bool hymalloc_thread_enter (void);

static __always_inline void
small_pause (void)
{
#if defined __aarch64__
  __asm__ volatile ("isb");
#elif defined __x86_64__
  __builtin_ia32_pause ();
#endif
}

static void __attribute_noinline__
small_lock_wait (hymalloc_lock_t *lock)
{
  if (atomic_load_relaxed (&small_spin))
    for (int i = 0; i < SMALL_SPINS; i++)
      {
	small_pause ();
	if (atomic_load_relaxed (lock) == 0 && hymalloc_trylock (lock) == 0)
	  return;
      }
  hymalloc_lock (lock);
}

/* As in malloc.c, a program with one thread takes no lock.  So a signal
   handler that allocates while the program is in fork does not wait for a lock
   that its own thread holds.  */
static __always_inline void
small_lock (hymalloc_lock_t *lock)
{
  if (!SINGLE_THREAD_P && __glibc_unlikely (hymalloc_trylock (lock) != 0))
    small_lock_wait (lock);
}

static __always_inline void
small_unlock (hymalloc_lock_t *lock)
{
  if (!SINGLE_THREAD_P)
    hymalloc_unlock (lock);
}

/* The classes of blocks of up to SMALL_TABLE bytes, one for every 16 bytes.  To
   compute them takes instructions of which each waits for the one before, and
   malloc waits for all of them.
   TO LEARN: the size of the table.  An estimate: 256 bytes are four lines of the
   cache on most machines, where the table begins with a line, and a program only
   uses those with its sizes.  Programs that often allocate larger blocks are
   thought to be few.  For those with sizes on both sides of the limit, the
   processor has to guess whether the table is used: a limit of 128 bytes, without
   a table, made larson 3% slower on average, and up to 6%.  A table for 1024
   bytes was about as good.  Measured on x86-64 processors of two makers, where
   cfrac became up to 2% faster, but not on all of them, and on one arm64
   processor, where it did not.  From: how many blocks are larger, and how often
   the lines are not in the cache.  */
#define SMALL_TABLE 4096
#define SMALL_1(c) (c)
#define SMALL_2(c) SMALL_1 (c), SMALL_1 (c)
#define SMALL_4(c) SMALL_2 (c), SMALL_2 (c)
#define SMALL_8(c) SMALL_4 (c), SMALL_4 (c)
#define SMALL_16(c) SMALL_8 (c), SMALL_8 (c)
#define SMALL_NEXT_8(times, c) \
  times (c), times ((c) + 1), times ((c) + 2), times ((c) + 3), \
  times ((c) + 4), times ((c) + 5), times ((c) + 6), times ((c) + 7)
static const uint8_t small_classes[] __attribute__ ((aligned (64))) =
{
  SMALL_NEXT_8 (SMALL_1, 0), SMALL_NEXT_8 (SMALL_1, 8),
  SMALL_NEXT_8 (SMALL_2, 16), SMALL_NEXT_8 (SMALL_4, 24),
  SMALL_NEXT_8 (SMALL_8, 32), SMALL_NEXT_8 (SMALL_16, 40)
};
_Static_assert (sizeof small_classes == SMALL_TABLE / 16,
		"small_classes does not fit SMALL_TABLE");

/* The class of blocks for BYTES, from 1 to SMALL_MAX.  */
static __always_inline unsigned int
small_class (size_t bytes)
{
  size_t n = bytes - 1;
  if (__glibc_likely (n < SMALL_TABLE))
    return small_classes[n >> 4];
  unsigned int shift = 60 - __builtin_clzl (n);
  return ((shift - 4) << 3) + (n >> shift);
}

/* The size of the blocks of that class.  */
static __always_inline size_t
small_round (size_t bytes)
{
  size_t n = bytes - 1;
  unsigned int shift = 60 - __builtin_clzl (n | 128);
  return ((n >> shift) + 1) << shift;
}

/* The class of the block MEM plus 1, or 0 if MEM is not from a slab.  */
static __always_inline unsigned int
small_kind_of (void *mem)
{
  uintptr_t a = (uintptr_t) mem;
  uintptr_t leaf = atomic_load_relaxed (&small_leaves[(a >> SMALL_LEAF_SHIFT)
						      % SMALL_LEAVES]);
  leaf += (uintptr_t) &small_leaf_0;
  return atomic_load_relaxed (&((struct small_leaf *) leaf)
			      ->kind[(a >> SMALL_PIECE_SHIFT)
				     % SMALL_LEAF_PIECES]);
}

static __always_inline size_t
small_size (unsigned int kind)
{
  return small_kinds[kind - 1].size;
}

/* small_leaf has 6 bits for the place of a piece in its slab.  */
_Static_assert (SMALL_MAX / 4096 <= 64, "SMALL_MAX is too large");

/* Called once, before any thread has a part.  Until then, malloc.c allocates
   all blocks.  */
static void
small_setup (void)
{
  for (unsigned int c = 0; c < SMALL_CLASSES; c++)
    {
      struct small_kind *k = &small_kinds[c];
      unsigned int group = c < 8 ? 0 : c / 8 - 1;
      size_t largest = 128UL << (c / 8);	/* Of the 8 sizes.  */
      size_t size = c < 8 ? (c + 1) * 16UL : (c % 8 + 9UL) << (group + 4);

      /* TO LEARN: the size of a slab.  An estimate: at least 15 blocks, so
	 that a new one is rarely needed.  A larger one is free less often.
	 Each size in use takes at least one page: a small program that uses 40
	 sizes needs 160 KiB for that if pages have 4 KiB, but 2.5 MiB if they
	 have 64 KiB.  From: how many slabs of the class are used and how full
	 they are.  */
      size_t pieces = MAX (largest / 4096, 1);
      size_t blocks = (pieces * SMALL_PIECE - CHUNK_HDR_SZ) / size;
      /* The largest power of 2 that divides the size, so that each block
	 starts at a multiple of it.  The bytes that no block uses are a
	 multiple of it too, so that this costs no block.  */
      size_t start = size & -size;

      size_t pack = SMALL_PACK_BYTES / size;
      pack = MAX (MIN (pack, SMALL_PACK_MAX), SMALL_PACK_MIN);

      k->size = size;
      k->inverse = ((1UL << 32) + size - 1) / size;
      k->start = start;
      k->blocks = blocks;
      k->pieces = pieces;
      k->pack = pack;
    }

  /* Now, since a thread can choose fewer CPUs for itself later.  */
  unsigned long cpus[64];
  int err = errno;
  if (sched_getaffinity (0, sizeof cpus, (cpu_set_t *) cpus) == 0)
    small_part_max = CPU_COUNT_S (sizeof cpus, (cpu_set_t *) cpus);
  __set_errno (err);
}

/* Return BYTES of memory that is never given back, zeroed, or NULL.  */
static void *
small_meta (size_t bytes)
{
  void *mem = NULL;

  bytes = ALIGN_UP (bytes, 64);
  small_lock (&small_meta_lock);
  if ((size_t) (small_meta_end - small_meta_pos) < bytes)
    {
      char *p = mmap (NULL, SMALL_META_BYTES, PROT_READ | PROT_WRITE,
		      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
      if (p != MAP_FAILED)
	{
	  small_meta_pos = p;
	  small_meta_end = p + SMALL_META_BYTES;
	}
    }
  if ((size_t) (small_meta_end - small_meta_pos) >= bytes)
    {
      mem = small_meta_pos;
      small_meta_pos += bytes;
    }
  small_unlock (&small_meta_lock);
  return mem;
}

/* Slabs.  */

/* Return the description of a new slab of CLASS for BIN, or NULL.  */
static struct small_slab *
small_slab_get (struct small_bin *bin, unsigned int class)
{
  small_lock (&bin->lock);
  struct small_slab *slab = bin->old;
  if (slab != NULL)
    bin->old = slab->next;
  small_unlock (&bin->lock);
  if (slab == NULL)
    slab = small_meta (sizeof (struct small_slab)
		       + (small_kinds[class].blocks + 63) / 64 * 8);
  if (slab != NULL)
    {
      slab->bin = bin;
      slab->class = class;
    }
  return slab;
}

static void
small_slab_put (struct small_slab *slab)
{
  struct small_bin *bin = slab->bin;
  small_lock (&bin->lock);
  slab->next = bin->old;
  bin->old = slab;
  small_unlock (&bin->lock);
}

/* The leaf for the address A, or NULL if there is no memory for it.  */
static struct small_leaf *
small_leaf_get (uintptr_t a)
{
  uintptr_t *link = &small_leaves[(a >> SMALL_LEAF_SHIFT) % SMALL_LEAVES];
  uintptr_t leaf = __atomic_load_n (link, __ATOMIC_ACQUIRE);
  if (leaf == 0)
    {
      struct small_leaf *new = small_meta (sizeof *new);
      if (new == NULL)
	return NULL;
      /* If another thread was faster, NEW is lost.  */
      if (__atomic_compare_exchange_n (link, &leaf,
				       (uintptr_t) new
				       - (uintptr_t) &small_leaf_0, false,
				       __ATOMIC_RELEASE, __ATOMIC_ACQUIRE))
	return new;
    }
  return (struct small_leaf *) ((uintptr_t) &small_leaf_0 + leaf);
}

/* Enter SLAB, of PIECES, in the table with KIND, or remove it if KIND is 0.
   Return false if there is no memory for that.  */
static bool
small_table_set (struct small_slab *slab, unsigned int pieces,
		 unsigned int kind)
{
  for (unsigned int i = 0; i < pieces; i++)
    {
      uintptr_t a = (uintptr_t) slab->chunk + i * SMALL_PIECE;
      struct small_leaf *leaf = small_leaf_get (a);
      if (leaf == NULL)
	{
	  if (i > 0)
	    small_table_set (slab, i, 0);
	  return false;
	}
      a = (a >> SMALL_PIECE_SHIFT) % SMALL_LEAF_PIECES;
      atomic_store_relaxed (&leaf->slab[a], (uintptr_t) slab + i);
      atomic_store_relaxed (&leaf->kind[a], kind);
    }
  return true;
}

/* The slab of the block MEM.  Store the start of its chunk in *CHUNK.  */
static __always_inline struct small_slab *
small_slab_of (void *mem, char **chunk)
{
  uintptr_t a = (uintptr_t) mem;
  uintptr_t leaf = atomic_load_relaxed (&small_leaves[(a >> SMALL_LEAF_SHIFT)
						      % SMALL_LEAVES]);
  struct small_leaf *l = (struct small_leaf *) (leaf
						+ (uintptr_t) &small_leaf_0);
  uintptr_t piece = a >> SMALL_PIECE_SHIFT;
  uintptr_t slab = atomic_load_relaxed (&l->slab[piece % SMALL_LEAF_PIECES]);
  /* A description starts at a multiple of 64.
     TO LEARN: not possible.  The number of a piece needs the lower 6 bits.  */
  *chunk = (char *) ((piece - slab % 64) << SMALL_PIECE_SHIFT);
  return (struct small_slab *) (slab & -64UL);
}

/* The caller has locked the arena, but not the bins: a number can be a little
   old.  Descriptions of slabs are never unmapped, only used again.  Another
   thread can be entering a slab in the table: arm64 can show its kind before
   its address, which is NULL then if there was none before.  */
static size_t
small_free_bytes (uintptr_t start, uintptr_t end)
{
  size_t result = 0;
  for (uintptr_t a = ALIGN_UP (start, SMALL_PIECE); a < end; a += SMALL_PIECE)
    {
      uintptr_t leaf = atomic_load_relaxed (&small_leaves[(a >> SMALL_LEAF_SHIFT)
							  % SMALL_LEAVES]);
      struct small_leaf *l = (struct small_leaf *) (leaf
						    + (uintptr_t) &small_leaf_0);
      uintptr_t piece = (a >> SMALL_PIECE_SHIFT) % SMALL_LEAF_PIECES;
      unsigned int kind = atomic_load_relaxed (&l->kind[piece]);
      if (kind == 0)
	continue;
      char *chunk;
      struct small_slab *slab = small_slab_of ((void *) a, &chunk);
      if (slab == NULL)
	continue;
      const struct small_kind *k = &small_kinds[kind - 1];
      /* The part of this piece.  */
      result += (atomic_load_relaxed (&slab->avail) * (size_t) k->size
		 / k->pieces);
    }
  return result;
}

/* Return a free chunk from the bins of AV with a place for a slab of NB bytes,
   or NULL.  The large free chunks are there, and not in the trees, if the
   release of idle memory is turned off.  The smallest are looked at first:
   those that other slabs have left have the right place.  */
static mchunkptr
small_find_bin (mstate av, INTERNAL_SIZE_T nb)
{
  for (unsigned int i = largebin_index (nb); i < NBINS; i++)
    {
      mbinptr bin = bin_at (av, i);
      mchunkptr p = last (bin);
      for (int tries = 0; p != bin && tries < SMALL_TRIES; tries++, p = p->bk)
	if (chunksize (p) >= small_skip (p) + nb)
	  return p;
    }
  return NULL;
}

/* Return a chunk of NB bytes or MALLOC_ALIGNMENT more at a multiple of
   SMALL_PIECE from the locked arena AV, or NULL.  */
static mchunkptr
small_chunk (mstate av, INTERNAL_SIZE_T nb)
{
  mchunkptr p = NULL;
  int flag = av != &main_arena ? NON_MAIN_ARENA : 0;
  struct line_node *n = line_find_slab (av, nb / SMALL_PIECE);
  if (n != NULL)
    p = line_take (av, n, small_skip (&n->chunk) + nb);
  else if (!line_enabled () && (p = small_find_bin (av, nb)) != NULL)
    {
      unlink_chunk (av, p);
      set_inuse_bit_at_offset (p, chunksize (p));
      set_head_size (p, chunksize (p) | flag);
    }
  else
    {
      av->no_mmap = true;
      void *mem = _int_malloc (av, nb + SMALL_PIECE + MINSIZE);
      av->no_mmap = false;
      if (mem == NULL)
	return NULL;
      p = mem2chunk (mem);
    }

  /* As _int_memalign.  But what is left at the end is not trimmed, since the
     next slab will need it.  */
  INTERNAL_SIZE_T size = chunksize (p);
  INTERNAL_SIZE_T skip = small_skip (p);
  if (skip != 0)
    {
      mchunkptr lead = p;
      p = chunk_at_offset (lead, skip);
      size -= skip;
      set_head (p, size | PREV_INUSE | flag);
      set_inuse_bit_at_offset (p, size);
      set_head_size (lead, skip | flag);
      _int_free_merge_chunk (av, lead, skip);
    }
  if (size - nb >= MINSIZE)
    {
      mchunkptr next = chunk_at_offset (p, size);
      mchunkptr rest = chunk_at_offset (p, nb);
      set_head_size (p, nb | flag);
      _int_free_create_chunk (av, rest, size - nb, next, chunksize (next), 0);
    }
  return p;
}

/* TO LEARN: from this size on, threads can share, see below.  An estimate: a
   program that uses all of such a block needs much longer for that than for the
   lock of the bin, about 1 us or more on any machine of today.  From: how long
   the program has the block, and how often threads wait for the lock.  */
#define SMALL_SHARED 16384

/* Return true if the threads of the part of this one share the blocks of KIND
   that are kept, and have no packs.  They do if one pack for each would be more
   than a slab, so that the memory does not grow with the number of threads: one
   that waits cannot give back what it has.
   TO LEARN: one slab is not an estimate: as much as a bin has at least if any
   block is in use.  */
static __always_inline bool
small_shared (const struct small_kind *k)
{
  return (__glibc_unlikely (k->size > SMALL_SHARED)
	  && (size_t) k->pack * atomic_load_relaxed (&small_mine->users)
	     > k->blocks);
}

/* Return a new slab for BIN, which is not locked, or NULL.  */
static struct small_slab *
small_slab_new (struct small_bin *bin, unsigned int class)
{
  const struct small_kind *k = &small_kinds[class];
  INTERNAL_SIZE_T nb = k->pieces * SMALL_PIECE;
  mchunkptr p = NULL;
  struct small_slab *slab = small_slab_get (bin, class);
  if (slab == NULL)
    return NULL;

  if (SINGLE_THREAD_P)
    p = small_chunk (&main_arena, nb);
  else
    {
      struct small_part *part = (struct small_part *) (bin - class);
      bool shared = small_shared (k);
      mstate av = shared ? atomic_load_relaxed (&part->shared) : NULL;
      /* If all threads of the arena have ended, malloc.c would trim it with
	 each slab that is freed.  */
      if (av != NULL && atomic_load_relaxed (&av->attached_threads) != 0)
	{
	  __libc_lock_lock (av->mutex);
	  p = small_chunk (av, nb);
	  __libc_lock_unlock (av->mutex);
	}
      if (p == NULL)
	{
	  arena_get (av, nb + SMALL_PIECE);
	  if (av == NULL)
	    {
	      /* There is no room for another arena.  Without a slab, each block
		 would be a mapping of its own.  */
	      av = &main_arena;
	      __libc_lock_lock (av->mutex);
	    }
	  p = small_chunk (av, nb);
	  if (p == NULL)
	    {
	      av = arena_get_retry (av, nb + SMALL_PIECE);
	      if (av != NULL)
		p = small_chunk (av, nb);
	    }
	  if (shared && p != NULL)
	    atomic_store_relaxed (&part->shared, av);
	  if (av != NULL)
	    __libc_lock_unlock (av->mutex);
	}
    }
  if (p == NULL)
    {
      small_slab_put (slab);
      return NULL;
    }

  slab->next = slab->prev = NULL;
  slab->chunk = p;
  slab->avail = k->blocks;
  slab->first = 0;
  /* The bits after the last block do no harm: small_take takes the lowest
     ones, and only AVAIL of them.  */
  memset (slab->map, 0xff, (k->blocks + 63) / 64 * 8);
  if (!small_table_set (slab, k->pieces, class + 1))
    {
      small_slab_put (slab);
      _int_free_chunk (arena_for_chunk (p), p, chunksize (p));
      return NULL;
    }
  struct small_part *part = (struct small_part *) (bin - class);
  size_t bytes = atomic_fetch_add_relaxed (&part->bytes, nb) + nb;
  uint64_t now, since = atomic_load_relaxed (&part->most_since);
  if (trim_now (&now) && now > since && now - since >= LINE_INTERVAL)
    {
      atomic_store_relaxed (&part->most_since, now);
      atomic_store_relaxed (&part->most, bytes);
    }
  else if (bytes > atomic_load_relaxed (&part->most))
    {
      atomic_store_relaxed (&part->most, bytes);
      small_owed |= SMALL_OWED_NOW;
    }
  /* If it is too much for 32 bits, some of it is forgotten.  */
  small_owed += nb;
  return slab;
}

/* SLAB, which has no used blocks, leaves the locked BIN.  Return its chunk,
   which is to be freed after that.  */
static mchunkptr
small_slab_remove (struct small_bin *bin, struct small_slab *slab)
{
  struct small_part *part = (struct small_part *) (bin - slab->class);
  size_t bytes = (size_t) small_kinds[slab->class].pieces * SMALL_PIECE;
  atomic_fetch_add_relaxed (&part->bytes, -bytes);
  small_table_set (slab, small_kinds[slab->class].pieces, 0);
  bin->slab_count--;
  slab->next = bin->old;
  bin->old = slab;
  return slab->chunk;
}

/* Give the pages of SLAB of the locked BIN that only free blocks use back to
   the system.  Return true if there are any.  */
static bool
small_slab_release (struct small_slab *slab, const struct small_kind *k)
{
  uintptr_t start = (uintptr_t) slab->chunk + k->start;
  bool result = false;
  /* The blocks from FROM to I are free.  */
  for (unsigned int from = 0, i = 0; i <= k->blocks; i++)
    if (i == k->blocks
	|| (slab->map[i / 64] >> i % 64 & 1) == 0)
      {
	uintptr_t lo = ALIGN_UP (start + from * (size_t) k->size,
				 GLRO (dl_pagesize));
	uintptr_t hi = ALIGN_DOWN (start + i * (size_t) k->size,
				   GLRO (dl_pagesize));
	if (lo < hi)
	  {
	    heap_release (arena_for_chunk (slab->chunk), lo, hi);
	    result = true;
	  }
	from = i + 1;
      }
  return result;
}

static void
small_link (struct small_bin *bin, struct small_slab *slab)
{
  slab->prev = NULL;
  slab->next = bin->slabs;
  if (slab->next != NULL)
    slab->next->prev = slab;
  atomic_store_relaxed (&bin->slabs, slab);
}

static void
small_unlink (struct small_bin *bin, struct small_slab *slab)
{
  if (slab->next != NULL)
    slab->next->prev = slab->prev;
  if (slab->prev != NULL)
    slab->prev->next = slab->next;
  else
    atomic_store_relaxed (&bin->slabs, slab->next);
}

/* Move up to LIMIT free blocks from the slabs of the locked BIN to MEM.
   Return how many.  Of each slab the lowest is last, since malloc starts
   there.  */
static unsigned int
small_take (struct small_bin *bin, void **mem, unsigned int limit,
	    const struct small_kind *k)
{
  unsigned int n = 0;
  for (int i = 0; i < SMALL_SLABS && n < limit; i++)
    {
      struct small_slab *slab = bin->slabs;
      if (slab == NULL)
	{
	  slab = bin->idle;
	  if (slab == NULL || n > 0)
	    break;
	  atomic_store_relaxed (&bin->idle, NULL);
	  small_link (bin, slab);
	}

      char *start = (char *) slab->chunk + k->start;
      unsigned int count = MIN (slab->avail, limit - n);
      void **next = mem + n + count;
      unsigned int word = slab->first;
      uint64_t bits = slab->map[word];
      for (unsigned int left = count; left > 0;)
	{
	  if (bits == 0)
	    {
	      slab->map[word] = 0;
	      bits = slab->map[++word];
	      continue;
	    }
	  /* The first run of free blocks, or as many of them as needed.  */
	  unsigned int from = __builtin_ctzl (bits);
	  uint64_t rest = ~(bits >> from);
	  unsigned int run = rest != 0 ? __builtin_ctzl (rest) : 64;
	  run = MIN (run, left);
	  left -= run;
	  bits &= ~(~0UL >> (64 - run) << from);
	  char *p = start + (word * 64UL + from) * k->size;
	  do
	    {
	      *--next = p;
	      p += k->size;
	    }
	  while (--run > 0);
	}
      slab->map[word] = bits;
      slab->first = word;

      slab->avail -= count;
      if (slab->avail == 0)
	small_unlink (bin, slab);
      n += count;
    }
  bin->taken += n;
  return n;
}

/* Put block I back into its SLAB of the locked BIN.  Return true if the slab
   has no used blocks any more and is not in the list.  */
static __always_inline bool
small_put (struct small_bin *bin, struct small_slab *slab, unsigned int i,
	   const struct small_kind *k)
{
  uint64_t bit = 1UL << i % 64;
  uint64_t bits = slab->map[i / 64];
  if (__glibc_unlikely ((bits & bit) != 0))
    {
      /* A handler of SIGABRT can call malloc.  */
      small_unlock (&bin->lock);
      malloc_printerr ("free(): double free detected");
    }
  slab->map[i / 64] = bits | bit;
  slab->first = MIN (slab->first, i / 64);
  unsigned int avail = slab->avail++;
  if (__glibc_unlikely (avail == 0))
    small_link (bin, slab);
  if (__glibc_likely (avail + 1 < k->blocks))
    return false;

  small_unlink (bin, slab);
  if (bin->idle != NULL)
    return true;
  atomic_store_relaxed (&bin->idle_since, 0);
  atomic_store_relaxed (&bin->idle, slab);
  return false;
}

/* That RETURNED blocks were put back is no mistake if their memory was needed
   for other sizes, those that went back first being needed first.  Forget
   these.  BIN is locked.  */
static __always_inline void
small_settle (struct small_part *part, struct small_bin *bin)
{
  if (bin->returned == 0)
    return;
  size_t needed = atomic_load_relaxed (&part->needed);
  if (needed <= bin->first)
    return;
  if (needed >= bin->last)
    bin->returned = 0;
  else
    {
      bin->returned -= ((double) bin->returned * (needed - bin->first)
			/ (bin->last - bin->first));
      bin->first = needed;
    }
}

/* The locked BIN needs a slab of BYTES.  If it had one that has gone since
   nobody needed it, that was too early.  And if it has put no blocks back that
   it needs again now, that is memory that other sizes have put back.  */
static __always_inline void
small_need (struct small_part *part, struct small_bin *bin, size_t bytes)
{
  if (bin->idle_doubt > bin->wait)
    atomic_store_relaxed (&bin->wait, bin->idle_doubt);
  bin->idle_doubt = 0;
  small_settle (part, bin);
  if (bin->returned != 0)
    return;
  /* It does not matter if two threads do this at the same time.  */
  size_t needed = atomic_load_relaxed (&part->needed) + bytes;
  atomic_store_relaxed (&part->needed,
			MIN (needed, atomic_load_relaxed (&part->put)));
}

/* As small_return, for at most SMALL_RETURN blocks.  SPARE: they were in a full
   pack, and the bin does not keep so many.  */
static __always_inline void
small_return_some (void **mem, unsigned int n, const struct small_kind *k,
		   bool spare)
{
  struct { struct small_slab *slab; uint64_t block; } b[SMALL_RETURN], *end;
  mchunkptr gone[SMALL_RETURN];
  unsigned int gone_count = 0;

  /* What needs no lock, and what brings the slabs into the cache.  */
  for (unsigned int i = 0; i < n; i++)
    {
      char *chunk;
      struct small_slab *slab = small_slab_of (mem[i], &chunk);
      uint64_t offset = (char *) mem[i] - chunk - k->start;
      uint64_t block = offset * k->inverse >> 32;
      if (__glibc_unlikely (block >= k->blocks || block * k->size != offset))
	malloc_printerr ("free(): invalid pointer");
      b[i].slab = slab;
      b[i].block = block;
      __builtin_prefetch (slab, 1);
      __builtin_prefetch (&slab->map[block / 64], 1);
    }

  /* One bin after the other.  A slab stays at least until its last block is
     back.  */
  for (end = b + n; end != b;)
    {
      struct small_bin *bin = b[0].slab->bin;
      unsigned int class = b[0].slab->class;
      typeof (end) other = b;
      small_lock (&bin->lock);
      for (typeof (end) i = b; i < end; i++)
	if (__glibc_unlikely (i->slab->bin != bin))
	  *other++ = *i;
	else if (__glibc_unlikely (small_put (bin, i->slab, i->block, k)))
	  gone[gone_count++] = small_slab_remove (bin, i->slab);
      bin->taken -= end - other;
      if (spare)
	{
	  struct small_part *part = (struct small_part *) (bin - class);
	  size_t bytes = (end - other) * (size_t) k->size;
	  small_settle (part, bin);
	  size_t put = atomic_fetch_add_relaxed (&part->put, bytes);
	  if (bin->returned == 0)
	    bin->first = put;
	  bin->last = put + bytes;
	  bin->returned += end - other;
	}
      small_unlock (&bin->lock);
      end = other;
    }

  for (unsigned int i = 0; i < gone_count; i++)
    _int_free_chunk (arena_for_chunk (gone[i]), gone[i], chunksize (gone[i]));
}

/* Put the N blocks at MEM of KIND back into their slabs.  Not all at once, so
   that a thread with a small stack can do it and no lock is held for long.  */
static void
small_return (void **mem, unsigned int n, const struct small_kind *kind,
	      bool spare)
{
  /* A copy, since the compiler cannot know that this does not change.  */
  const struct small_kind copy = *kind;
  /* One call, since each has its own arrays on the stack.  */
  unsigned int count;
  do
    {
      count = MIN (n, SMALL_RETURN);
      small_return_some (mem, count, &copy, spare);
      mem += count;
      n -= count;
    }
  while (n > 0);
}

/* N blocks were taken from slabs of the locked BIN, since it had no full pack.
   If they had been put back because it did not keep so many, that was a
   mistake.  */
static __always_inline void
small_learn (struct small_bin *bin, unsigned int class, unsigned int n)
{
  small_settle ((struct small_part *) (bin - class), bin);
  size_t again = MIN (bin->returned, n);
  if (again == 0)
    return;
  bin->returned -= again;
  atomic_store_relaxed (&bin->keep, bin->keep + again);
  if (bin->doubt > bin->wait)
    atomic_store_relaxed (&bin->wait, bin->doubt);
  bin->doubt = 0;
}

/* The same if the calling thread takes less than a pack from a BIN of its part:
   then it did not matter that it had no full one.  */
static __always_inline void
small_again (struct small_bin *bin, unsigned int n)
{
  small_settle (small_mine, bin);
  bin->returned -= MIN (bin->returned, n);
}

/* Packs.  */

static struct small_pack *
small_pack_new (const struct small_kind *k)
{
  struct small_pack *pack = small_meta (sizeof (struct small_pack)
					+ k->pack * sizeof (void *));
  /* Have the page faults now, and not with a lock held.  */
  if (pack != NULL)
    pack->next = pack->mem[k->pack - 1] = NULL;
  return pack;
}

/* Return a pack from BIN or a new one, or NULL.  It has *N blocks and is not
   full.  */
static struct small_pack *
small_pack_get (struct small_bin *bin, const struct small_kind *k,
		unsigned int *n)
{
  small_lock (&bin->lock);
  struct small_pack *pack = bin->going;
  *n = bin->going_count;
  if (pack != NULL)
    {
      atomic_store_relaxed (&bin->going, NULL);
      bin->going_count = 0;
    }
  else if ((pack = bin->empty) != NULL)
    bin->empty = pack->next;
  small_unlock (&bin->lock);
  return pack != NULL ? pack : small_pack_new (k);
}

/* Leave the empty PACK to BIN.  */
static void
small_pack_put (struct small_bin *bin, struct small_pack *pack)
{
  small_lock (&bin->lock);
  pack->next = bin->empty;
  bin->empty = pack;
  small_unlock (&bin->lock);
}

/* Return true if BIN keeps one more full pack.  */
static __always_inline bool
small_room (struct small_bin *bin, const struct small_kind *k)
{
  return ((atomic_load_relaxed (&bin->full_count) + 1UL) * k->pack
	  <= atomic_load_relaxed (&bin->keep));
}

/* Give the full PACK to the bin of its first block and return an empty one.
   But if the bin has enough of them, put the first LIMIT blocks of PACK back
   into their slabs and return it with the others.  Their number is in *N.  */
static struct small_pack *
small_pack_send (struct small_pack *pack, unsigned int limit, unsigned int *n,
		 const struct small_kind *k)
{
  char *chunk;
  struct small_bin *bin = small_slab_of (pack->mem[0], &chunk)->bin;

  while (small_room (bin, k))
    {
      small_lock (&bin->lock);
      struct small_pack *empty = bin->empty;
      if (empty != NULL && small_room (bin, k))
	{
	  bin->empty = empty->next;
	  pack->next = bin->full;
	  bin->full = pack;
	  atomic_store_relaxed (&bin->full_count, bin->full_count + 1);
	  small_unlock (&bin->lock);
	  *n = 0;
	  return empty;
	}
      small_unlock (&bin->lock);
      if (empty == NULL)
	{
	  empty = small_pack_new (k);
	  if (empty == NULL)
	    break;
	  small_pack_put (bin, empty);
	}
    }
  small_return (pack->mem, limit, k, true);
  *n = k->pack - limit;
  memmove (pack->mem, pack->mem + limit, *n * sizeof (void *));
  return pack;
}

/* Threads.  */

static struct small_part *
small_part (unsigned int i)
{
  return i == 0 ? &small_part_0 : &small_parts_1[i - 1];
}

static void
small_attach (void)
{
  static bool asked;
  small_lock (&small_parts_lock);
  if (small_part_0.users > 0 && !asked)
    {
      asked = true;
      unsigned int n = get_nprocs ();
      atomic_store_relaxed (&small_spin, n > 1);
      if (small_part_max != 0)
	n = MIN (n, small_part_max);
      /* Set by users for less memory.  */
      if (mp_.arena_max != 0)
	n = MIN (n, mp_.arena_max);
      void *p = MAP_FAILED;
      if (n > 1)
	p = mmap (NULL, (n - 1) * sizeof (struct small_part),
		  PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
      if (p != MAP_FAILED)
	{
	  small_parts_1 = p;
	  atomic_store_relaxed (&small_part_count, n);
	}
    }
  unsigned int best = 0;
  for (unsigned int i = 1; i < small_part_count; i++)
    if (small_part (i)->users < small_part (best)->users)
      best = i;
  small_mine = small_part (best);
  atomic_store_relaxed (&small_mine->users, small_mine->users + 1);
  small_owed = small_mine->owed;
  small_mine->owed = 0;
  if (best >= small_part_used)
    __atomic_store_n (&small_part_used, best + 1, __ATOMIC_RELEASE);
  small_unlock (&small_parts_lock);
}

static __always_inline void
small_use (struct small_slot *s, struct small_pack *pack, unsigned int n,
	   const struct small_kind *k)
{
  s->top = pack->mem + n;
  s->end = pack->mem + k->pack;
}

static __always_inline struct small_pack *
small_used (struct small_slot *s, const struct small_kind *k)
{
  return (struct small_pack *) ((char *) (s->end - k->pack)
				- offsetof (struct small_pack, mem));
}

/* Give all blocks of the calling thread back.  */
static void
small_flush (void)
{
  for (unsigned int c = 0; c < SMALL_CLASSES; c++)
    {
      const struct small_kind *k = &small_kinds[c];
      struct small_slot *s = &small_slots[c];
      if (s->end == SMALL_NO_PACK)
	continue;
      struct small_bin *bin = &small_mine->bins[c];
      struct small_pack *pack = small_used (s, k);
      struct small_pack *other = pack->next;
      unsigned int n = s->top - pack->mem;
      s->top = s->end = SMALL_NO_PACK;
      if (other != NULL)
	{
	  unsigned int left;
	  if (other->mem[0] != NULL)
	    other = small_pack_send (other, k->pack, &left, k);
	  small_pack_put (bin, other);
	}
      if (n == k->pack)
	pack = small_pack_send (pack, n, &n, k);
      else if (n > 0)
	{
	  /* The next thread can have it.  */
	  small_lock (&bin->lock);
	  bool left = bin->going == NULL;
	  if (left)
	    {
	      atomic_store_relaxed (&bin->going, pack);
	      bin->going_count = n;
	      bin->going_spare = false;
	    }
	  small_unlock (&bin->lock);
	  if (left)
	    continue;
	  small_return (pack->mem, n, k, false);
	}
      small_pack_put (bin, pack);
    }
}

/* Put the blocks of all packs of PART back into their slabs.  */
static void
small_empty (struct small_part *part)
{
  for (unsigned int c = 0; c < SMALL_CLASSES; c++)
    {
      struct small_bin *bin = &part->bins[c];
      const struct small_kind *k = &small_kinds[c];
      small_lock (&bin->lock);
      struct small_pack *full = bin->full, *going = bin->going;
      unsigned int n = bin->going_count;
      bin->full = NULL;
      atomic_store_relaxed (&bin->going, NULL);
      atomic_store_relaxed (&bin->full_count, 0);
      bin->low = bin->going_count = 0;
      small_unlock (&bin->lock);
      if (going != NULL)
	{
	  small_return (going->mem, n, k, false);
	  small_pack_put (bin, going);
	}
      while (full != NULL)
	{
	  struct small_pack *next = full->next;
	  small_return (full->mem, k->pack, k, false);
	  small_pack_put (bin, full);
	  full = next;
	}
    }
}

/* Free the slab that BIN has kept without used blocks.  */
static void
small_free_idle (struct small_bin *bin)
{
  small_lock (&bin->lock);
  mchunkptr idle = NULL;
  if (bin->idle != NULL)
    idle = small_slab_remove (bin, bin->idle);
  atomic_store_relaxed (&bin->idle, NULL);
  small_unlock (&bin->lock);
  if (idle != NULL)
    _int_free_chunk (arena_for_chunk (idle), idle, chunksize (idle));
}

/* The calling thread has no packs from now on.  If it was the last one of its
   part, what the part has kept goes back too, so that line_last_thread can
   release it.  But as there, if that happened a short time ago too, the next
   thread will need it again, and small_relax does it later.  */
static void
small_detach (void)
{
  struct small_part *part = small_mine;
  if (part == NULL)
    return;
  small_flush ();
  small_mine = NULL;
  uint64_t now;
  bool timed = trim_now (&now), last = false;
  small_lock (&small_parts_lock);
  atomic_store_relaxed (&part->users, part->users - 1);
  /* The next thread makes room for the slabs of this one.  */
  part->owed += small_owed & ~SMALL_OWED_NOW;
  small_owed = 0;
  small_late = false;
  if (part->users == 0 && timed)
    {
      uint64_t before = part->ended;
      part->ended = now;
      last = before == 0 || now - before >= LINE_INTERVAL;
      if (last)
	part->owed = 0;
    }
  small_unlock (&small_parts_lock);
  if (last)
    {
      small_empty (part);
      for (unsigned int c = 0; c < SMALL_CLASSES; c++)
	small_free_idle (&part->bins[c]);
    }
}

/* Make sure that the calling thread can have packs.  Return false if it
   cannot: it ends, or the user wants to have the blocks filled or not cached.
   This can call malloc and free.  */
static bool
small_enter (void)
{
  if (!hymalloc_thread_enter () || mp_.tcache_count == 0)
    return false;
  int err = errno;
  if (perturb_byte != 0)
    small_detach ();
  else if (small_mine == NULL)
    small_attach ();
  __set_errno (err);
  return small_mine != NULL;
}

/* Release idle memory of AV, unless it is locked.  Return the time in ms when
   that can be done again, or 0.  */
static uint64_t
small_release_arena (mstate av)
{
  if (!SINGLE_THREAD_P && __libc_lock_trylock (av->mutex) != 0)
    return 0;
  /* This releases only what is in the trees, and _int_malloc is rarely called
     to put the chunk outside of them there.  */
  mchunkptr p = line_outside (av);
  if (p != NULL)
    {
      line_use_cut (av, p);
      unlink_chunk (av, p);
      line_insert (av, p, MAX (av->line_rest, (uintptr_t) p));
    }
  line_note_use (av, 0);
  line_after_free (av);
  uint64_t next = av->line_next / 1000000;
  if (!SINGLE_THREAD_P)
    __libc_lock_unlock (av->mutex);
  return next;
}

/* Nobody frees in an arena any more if its threads have ended, or if they wait
   and other threads have freed their blocks, or if they rarely free.  Look at
   one arena at the time NOW, in turn, but not if somebody else has just done
   that, and stay there while it has more to release.  All of them together have
   the budget of one.  Return as small_release_arena does.
   TO LEARN: just is less than SMALL_REST ago, an estimate: a thread that frees
   more often looks itself.  From: whether the lock of the arena was taken.  */
static uint64_t
small_release_ended (uint64_t now)
{
  static mstate last = &main_arena;
  static uint64_t next;
  if (SINGLE_THREAD_P)
    return 0;
  uint64_t time = atomic_load_relaxed (&next);
  if (now < time)
    return time;
  /* After this, all of a new arena is seen.  */
  mstate before = atomic_load_relaxed (&last);
  mstate av = __atomic_load_n (&before->next, __ATOMIC_ACQUIRE);
  atomic_store_relaxed (&last, av);
  uint64_t clock = atomic_load_relaxed (&av->line_clock);
  if (atomic_load_relaxed (&av->attached_threads) != 0
      && clock != atomic_load_relaxed (&av->line_seen)
      && (clock >= now || now - clock < SMALL_REST))
    {
      atomic_store_relaxed (&av->line_seen, clock);
      return 0;
    }
  time = small_release_arena (av);
  /* Only a small part goes at once.  */
  if (time >= now)
    atomic_store_relaxed (&last, before);
  atomic_store_relaxed (&next, time);
  atomic_store_relaxed (&av->line_seen,
			atomic_load_relaxed (&av->line_clock));
  return time;
}

/* The locked BIN, which has no pack that is partly full, begins to take blocks
   from its first full pack.  */
static __always_inline void
small_go (struct small_bin *bin, const struct small_kind *k)
{
  struct small_pack *going = bin->full;
  atomic_store_relaxed (&bin->going, going);
  bin->going_count = k->pack;
  bin->going_spare = true;
  bin->full = going->next;
  atomic_store_relaxed (&bin->full_count, bin->full_count - 1);
}

/* That pack is empty.  */
static __always_inline void
small_gone (struct small_bin *bin)
{
  struct small_pack *going = bin->going;
  atomic_store_relaxed (&bin->going, NULL);
  going->next = bin->empty;
  bin->empty = going;
}

/* If some of the full packs of BIN were not needed since it has begun to watch
   them, one goes: put up to SMALL_RETURN of its blocks back into their slabs.
   If they are needed again later, it was too early, and the next time it
   watches twice as long, but not longer than uses of other memory are
   remembered.  NOW is the time, or 0 if one is to go in any case.  Return how
   many blocks went.
   TO LEARN: this is learning, and twice is how fast.  With less, it needs more
   mistakes until it knows how long a pause of the program lasts; with more, it
   keeps memory for longer than needed.  A mistake costs what it takes to put a
   pack back and to take it again, which is the same number of instructions on
   all machines.  */
static unsigned int
small_drain (struct small_bin *bin, const struct small_kind *k, uint64_t now)
{
  void *mem[SMALL_RETURN];
  unsigned int n = 0;
  bool spare = false;
  small_lock (&bin->lock);
  struct small_pack *going = bin->going;
  if (going == NULL)
    {
      bool idle = now == 0;
      /* Another thread can have begun after this one has read the clock.  */
      if (now > bin->since && now - bin->since >= bin->wait)
	{
	  idle = bin->since != 0 && bin->low > 0;
	  if (idle)
	    bin->doubt = MIN (2 * (now - bin->since), LINE_INTERVAL);
	  else
	    {
	      bin->since = now;
	      bin->low = bin->full_count;
	    }
	}
      if (idle && bin->full != NULL)
	{
	  going = bin->full;
	  small_go (bin, k);
	  bin->low -= bin->low > 0;
	  atomic_store_relaxed (&bin->keep,
				bin->keep - MIN (bin->keep, k->pack));
	}
    }
  if (going != NULL)
    {
      spare = bin->going_spare;
      n = MIN (bin->going_count, SMALL_RETURN);
      bin->going_count -= n;
      memcpy (mem, going->mem + bin->going_count, n * sizeof *mem);
      if (bin->going_count == 0)
	small_gone (bin);
    }
  small_unlock (&bin->lock);
  if (n > 0)
    small_return (mem, n, k, spare);
  return n;
}

static __always_inline bool
small_drainable (struct small_bin *bin)
{
  return (atomic_load_relaxed (&bin->full_count) != 0
	  || atomic_load_relaxed (&bin->going) != NULL);
}

/* Free the slab that BIN has kept without used blocks if nobody has needed it
   for as long as small_drain watches packs, and learn from it in the same way.
   Return true if it went.  */
static bool
small_drain_idle (struct small_bin *bin, uint64_t now)
{
  if (atomic_load_relaxed (&bin->idle) == NULL)
    return false;
  uint64_t since = atomic_load_relaxed (&bin->idle_since);
  if (since == 0)
    {
      atomic_store_relaxed (&bin->idle_since, now);
      return false;
    }
  if (now <= since || now - since < atomic_load_relaxed (&bin->wait))
    return false;
  mchunkptr idle = NULL;
  small_lock (&bin->lock);
  /* It can be another one now.  */
  if (bin->idle != NULL && atomic_load_relaxed (&bin->idle_since) == since)
    {
      idle = small_slab_remove (bin, bin->idle);
      atomic_store_relaxed (&bin->idle, NULL);
      bin->idle_doubt = MIN (2 * (now - since), LINE_INTERVAL);
    }
  small_unlock (&bin->lock);
  if (idle != NULL)
    _int_free_chunk (arena_for_chunk (idle), idle, chunksize (idle));
  return idle != NULL;
}

/* Put blocks of class C from packs of the calling thread back into their slabs
   if it has not used the class since the last look: up to SMALL_RETURN.  Return
   how many went.  */
static unsigned int
small_drain_own (unsigned int c)
{
  struct small_slot *s = &small_slots[c];
  unsigned int count = 0;
  if (SMALL_SEEN (s->top) == small_seen[c] && s->end != SMALL_NO_PACK)
    {
      const struct small_kind *k = &small_kinds[c];
      struct small_pack *pack = small_used (s, k), *other = pack->next;
      unsigned int n = s->top - pack->mem;
      if (n == 0)
	{
	  /* It starts again with a few blocks.  */
	  small_refills[c] = 0;
	  if (other != NULL && other->mem[0] != NULL)
	    {
	      pack->next = NULL;
	      pack->mem[0] = NULL;
	      other->next = pack;
	      small_use (s, other, k->pack, k);
	      n = k->pack;
	    }
	}
      count = MIN (n, SMALL_RETURN);
      s->top -= count;
      if (count > 0)
	small_return (s->top, count, k, false);
    }
  small_seen[c] = SMALL_SEEN (s->top);
  return count;
}

/* The thread has got new slabs.  So that the program does not need more and
   more memory, as many bytes of blocks of other sizes than CLASS go back to
   their slabs.  This does it for up to SMALL_RETURN blocks, so that no call
   takes long: in a free that puts no other blocks back, and if the part had
   more than ever with one of these slabs, also once for each slab in malloc,
   until all is done, see small_pay.  First come packs of the thread, of one size each
   time: it does not need them if it has not used them while it looked at all
   the others.  Then come the full packs of the largest blocks, for which the
   least work gives the most memory; and all of one size before the next, since
   a slab goes only when all its blocks are back.  Return false if there was
   nothing to put back.
   TO LEARN: as much as the new slabs have is not an estimate: with less, a
   program whose sizes change needs more and more memory, and with more, blocks
   go for which nobody has asked.  */
static bool
small_make_room (unsigned int class)
{
  unsigned int c = small_bin_next, n = 0;
  if (c != class)
    n = small_drain_own (c);
  if (n == 0)
    {
      small_bin_next = c + 1 < SMALL_CLASSES ? c + 1 : 0;
      for (c = SMALL_CLASSES; n == 0 && c > 0;)
	if (--c != class && small_drainable (&small_mine->bins[c]))
	  n = small_drain (&small_mine->bins[c], &small_kinds[c], 0);
    }
  if (n == 0 || n * small_kinds[c].size >= (small_owed & ~SMALL_OWED_NOW))
    {
      small_owed = 0;
      small_late = false;
    }
  else
    small_owed -= n * small_kinds[c].size;
  return n != 0;
}

/* malloc has taken blocks of CLASS from a bin, or from a new slab if MADE.  The
   call that makes a slab takes long already, so the next one makes room for it,
   whether it makes one too or not.  */
static __always_inline void
small_pay (unsigned int class, bool made)
{
  bool late = small_late;
  small_late = made && (small_owed & SMALL_OWED_NOW) != 0;
  if (late && (small_owed & SMALL_OWED_NOW) != 0)
    small_make_room (class);
}

/* Look for packs that were not used for some time at the time NOW: those of
   the thread, and those of the next bins, of all parts in turn, until some have
   to go.  Return true if there can be more.
   TO LEARN: a thread looks at its own packs once in LINE_INTERVAL, which is an
   estimate, see malloc.c.  From: how soon a size is used again, as a bin learns
   it for its packs.  */
static bool
small_relax (uint64_t now)
{
  if (now - small_clock_own >= LINE_INTERVAL)
    {
      small_clock_own = now;
      small_own_next = 0;
    }
  for (; small_own_next < SMALL_CLASSES; small_own_next++)
    if (small_drain_own (small_own_next) > 0)
      return true;

  static unsigned int next;
  unsigned int bins = (__atomic_load_n (&small_part_used, __ATOMIC_ACQUIRE)
		       * SMALL_CLASSES);
  /* No thread has a part if all blocks come from malloc.c.  */
  if (bins == 0)
    return false;
  unsigned int at = atomic_load_relaxed (&next) % bins;
  unsigned int c = at % SMALL_CLASSES, i = at / SMALL_CLASSES;
  struct small_part *part = small_part (i);
  bool more = false;
  for (unsigned int n = 0, looks = 0; n < SMALL_CLASSES && looks < SMALL_LOOK;
       n++)
    {
      if (small_drainable (&part->bins[c]))
	{
	  looks++;
	  more = small_drain (&part->bins[c], &small_kinds[c], now) > 0;
	}
      else
	more = small_drain_idle (&part->bins[c], now);
      if (more)
	break;
      if (++c == SMALL_CLASSES)
	{
	  c = 0;
	  i = (i + 1) * SMALL_CLASSES < bins ? i + 1 : 0;
	  part = small_part (i);
	}
    }
  atomic_store_relaxed (&next, i * SMALL_CLASSES + c);
  return more;
}

/* The same if the time that it took before is within the budget.  Without a
   budget for the release of idle memory, it is 1%.
   TO LEARN: not to be learned: it is what the user wants to spend.  The 1% is
   an estimate of what nobody notices, on any machine, since the time is
   measured.  */
static void
small_relax_paid (uint64_t now)
{
  uint64_t begin, end;
  if (!trim_clock (&begin) || begin < small_next)
    return;
  small_more = small_relax (now);
  if (trim_clock (&end))
    small_next = end + MIN ((end - begin) * 1000
			    / (line_enabled () ? mp_.trim_overhead : 10),
			    (uint64_t) LINE_INTERVAL * 1000000);
}

/* free calls this now and then, with a block MEM of a slab that the thread has,
   or NULL.  In malloc.c, the frees of chunks have idle memory released.  As
   long as no slab becomes free, this does it instead.  There are three things
   to do, of which it does one at a time, in turn, so that no call takes long:
   one for each step of the clock while there is something to do, and less and
   less often, up to SMALL_REST, while there is not.  */
static void
small_release_idle (void *mem)
{
  uint64_t now;
  small_skips = TRIM_SKIP_MAX;
  if (!trim_now (&now))
    return;
  if (now == small_clock)
    {
      small_skips = small_skips_next;
      small_skips_next = MIN (2 * small_skips_next + 1, TRIM_SKIP_MAX);
      if (small_more)
	small_relax_paid (now);
      return;
    }
  small_skips_next = (now - small_clock < small_rest / SMALL_READS
		      ? MIN (2 * small_skips_next + 1, TRIM_SKIP_MAX)
		      : small_skips_next / 2);
  small_clock = now;
  uint32_t since = (uint32_t) now - small_looked;
  if (since < small_rest)
    {
      small_skips = small_skips_next;
      return;
    }
  small_looked = now;
  /* When an arena can spend time again, or 0: not before NOW if it did so now,
     and then there can be more.  */
  uint64_t next = 0;
  small_turn = small_turn < 2 ? small_turn + 1 : 0;
  if (small_turn == 0)
    small_relax_paid (now);
  else if (!line_enabled ())
    ;
  else if (small_turn == 1)
    {
      mstate av = thread_arena;
      if (mem != NULL)
	{
	  char *chunk;
	  small_slab_of (mem, &chunk);
	  av = arena_for_chunk ((mchunkptr) chunk);
	}
      if (av != NULL)
	next = small_release_arena (av);
    }
  else
    next = small_release_ended (now);
  /* Rest only after a look of each kind has found nothing, and begin again if
     the thread did not call this for a while.
     TO LEARN: that is twice SMALL_REST, an estimate.  It has to be more than
     the longest rest, of which a look can be up to 1/4 late, and one step of the
     clock.  From: the usual time between two calls of the thread.  */
  if (small_more || next >= now || since >= 2 * SMALL_REST)
    small_quiet = small_rest = 0;
  else if (small_quiet < 2)
    small_quiet++;
  else
    small_rest = MIN (2 * small_rest + 1, SMALL_REST);
  if (small_rest == 0)
    small_skips_next = 0;
  small_skips = small_skips_next;
}

/* malloc and free.  */

/* Exchange the empty PACK of the thread for a full one of the locked BIN, which
   has one.  OTHER is the other pack of the thread, or NULL.  */
static __always_inline struct small_pack *
small_exchange (struct small_bin *bin, struct small_pack *pack,
		struct small_pack *other)
{
  struct small_pack *full = bin->full;
  bin->full = full->next;
  atomic_store_relaxed (&bin->full_count, bin->full_count - 1);
  bin->low = MIN (bin->low, bin->full_count);
  if (other == NULL)
    {
      pack->mem[0] = NULL;
      other = pack;
    }
  else
    {
      pack->next = bin->empty;
      bin->empty = pack;
    }
  full->next = other;
  return full;
}

/* PACK, which is the one in use, and OTHER of the thread are empty, and so is
   the bin of CLASS of its part.  Take what the bins of the other parts have, so
   that a program whose threads take turns in having much memory does not need
   that of all of them together: a full pack if there is one, or as many blocks
   as a slab has.  Return the pack to use now, with *N blocks.  This is only for
   a thread that needs a new slab otherwise, since a block that goes from part
   to part comes from the cache of another CPU, and only for one that has taken
   many blocks: of two threads that have a few blocks of one slab each, one
   would slow down the other when it writes to them.  With many parts it looks
   at SMALL_SLABS of them, the next time at the next ones, but again first at one
   that had a full pack.  Not tried on a machine where some memory is slower for
   some CPUs.  */
static struct small_pack *
small_other_part (unsigned int class, struct small_pack *pack,
		  struct small_pack *other, unsigned int *n)
{
  const struct small_kind *k = &small_kinds[class];
  struct small_bin *bin, *found = NULL;
  unsigned int parts = __atomic_load_n (&small_part_used, __ATOMIC_ACQUIRE);
  unsigned int mine = (small_mine == &small_part_0 ? 0
		       : small_mine - small_parts_1 + 1);
  for (unsigned int i = 1; i < parts && i <= SMALL_SLABS; i++)
    {
      unsigned int at = small_part_next < parts ? small_part_next : 0;
      if (at == mine)
	at = at + 1 < parts ? at + 1 : 0;
      small_part_next = at + 1;
      bin = &small_part (at)->bins[class];
      if (atomic_load_relaxed (&bin->full_count) != 0)
	{
	  small_lock (&bin->lock);
	  bool full = bin->full != NULL;
	  if (full)
	    {
	      pack = small_exchange (bin, pack, other);
	      if (other == NULL)
		{
		  /* The empty one stays in this part.  Otherwise it would have
		     one less for each thread that ends in the other part, and
		     need new ones again and again.  */
		  pack->next->next = bin->empty;
		  bin->empty = pack->next;
		  pack->next = NULL;
		}
	    }
	  small_unlock (&bin->lock);
	  if (full)
	    {
	      *n = k->pack;
	      small_part_next = at;
	      return pack;
	    }
	}
      else if (found == NULL
	       && (atomic_load_relaxed (&bin->slabs) != NULL
		   || atomic_load_relaxed (&bin->idle) != NULL))
	found = bin;
    }
  *n = 0;
  if (found != NULL)
    {
      small_lock (&found->lock);
      *n = small_take (found, pack->mem, k->pack, k);
      small_learn (found, class, *n);
      small_unlock (&found->lock);
    }
  return pack;
}

/* As small_malloc_slow, for a CLASS that is shared.  */
static void *
small_malloc_shared (unsigned int class)
{
  const struct small_kind *k = &small_kinds[class];
  struct small_bin *bin = &small_mine->bins[class];
  void *mem = NULL;
  small_lock (&bin->lock);
  struct small_pack *going = bin->going;
  if (going == NULL && bin->full != NULL)
    {
      going = bin->full;
      small_go (bin, k);
      bin->low = MIN (bin->low, bin->full_count);
    }
  if (going != NULL)
    {
      mem = going->mem[--bin->going_count];
      if (bin->going_count == 0)
	small_gone (bin);
    }
  else
    small_again (bin, small_take (bin, &mem, 1, k));
  small_unlock (&bin->lock);
  if (mem != NULL)
    {
      small_pay (class, false);
      return mem;
    }

  struct small_slab *slab = small_slab_new (bin, class);
  if (slab != NULL)
    {
      small_lock (&bin->lock);
      bin->slab_count++;
      small_need (small_mine, bin, k->pieces * SMALL_PIECE);
      small_link (bin, slab);
      small_again (bin, small_take (bin, &mem, 1, k));
      small_unlock (&bin->lock);
    }
  small_pay (class, true);
  return mem;
}

/* Return a block of CLASS, of which the pack in use of the thread has none, or
   NULL to have it allocated by malloc.c.  */
static void * __attribute_noinline__
small_malloc_slow (unsigned int class)
{
  const struct small_kind *k = &small_kinds[class];
  struct small_slot *s = &small_slots[class];
  int err = errno;

  if ((s->end == SMALL_NO_PACK || perturb_byte != 0) && !small_enter ())
    return NULL;
  if (s->top[-1] != NULL)
    return *--s->top;
  if (s->end == SMALL_NO_PACK && small_shared (k))
    {
      void *mem = small_malloc_shared (class);
      __set_errno (err);
      return mem;
    }

  struct small_bin *bin = &small_mine->bins[class];
  struct small_pack *pack, *other = NULL;
  if (s->end != SMALL_NO_PACK)
    {
      pack = small_used (s, k);
      other = pack->next;
    }
  else
    {
      unsigned int left;
      pack = small_pack_get (bin, k, &left);
      if (pack == NULL)
	{
	  __set_errno (err);
	  return NULL;
	}
      pack->next = NULL;
      if (left > 0)
	{
	  small_use (s, pack, left, k);
	  __set_errno (err);
	  return *--s->top;
	}
    }

  if (other != NULL && other->mem[0] != NULL)
    {
      pack->next = NULL;
      pack->mem[0] = NULL;
      other->next = pack;
      small_use (s, other, k->pack, k);
      return *--s->top;
    }

  /* A thread that takes only a few blocks does not get many.  */
  unsigned int n = k->pack;
  unsigned int limit = MIN (SMALL_FIRST << small_refills[class], n);
  if (limit < n || small_refills[class] == 0)
    small_refills[class]++;
  small_lock (&bin->lock);
  if (bin->full != NULL
      && (limit == n || (bin->slabs == NULL && bin->idle == NULL)))
    pack = small_exchange (bin, pack, other);
  else
    {
      n = small_take (bin, pack->mem, limit, k);
      if (limit == k->pack)
	small_learn (bin, class, n);
      else
	small_again (bin, n);
    }
  small_unlock (&bin->lock);

  if (n == 0 && limit == k->pack)
    pack = small_other_part (class, pack, other, &n);
  bool made = n == 0;
  if (made)
    {
      struct small_slab *slab = small_slab_new (bin, class);
      if (slab != NULL)
	{
	  small_lock (&bin->lock);
	  bin->slab_count++;
	  small_need (small_mine, bin, k->pieces * SMALL_PIECE);
	  small_link (bin, slab);
	  n = small_take (bin, pack->mem, limit, k);
	  if (limit == k->pack)
	    small_learn (bin, class, n);
	  else
	    small_again (bin, n);
	  small_unlock (&bin->lock);
	}
    }
  small_use (s, pack, n, k);
  small_pay (class, made);
  __set_errno (err);
  return n > 0 ? *--s->top : NULL;
}

/* Free the block MEM of CLASS.  The pack in use of the thread is full.  */
static void __attribute_noinline__
small_free_slow (void *mem, unsigned int class)
{
  const struct small_kind *k = &small_kinds[class];
  struct small_slot *s = &small_slots[class];
  int err = errno;

  if ((s->end == SMALL_NO_PACK || perturb_byte != 0) && !small_enter ())
    {
      free_perturb (mem, k->size);
      small_return (&mem, 1, k, false);
      __set_errno (err);
      return;
    }
  if (s->end == SMALL_NO_PACK && small_shared (k))
    {
      small_return (&mem, 1, k, false);
      if (small_owed != 0 && small_make_room (class))
	;
      else if (--small_skips < 0)
	small_release_idle (NULL);
      __set_errno (err);
      return;
    }
  if (__glibc_unlikely (s->top[-1] == mem))
    malloc_printerr ("free(): double free detected");
  if (s->top == s->end)
    {
      struct small_pack *pack = NULL, *other = NULL;
      unsigned int n = 0;
      bool first = s->end == SMALL_NO_PACK, back = false;
      if (!first)
	{
	  pack = small_used (s, k);
	  other = pack->next;
	  /* A second pack is for a thread that also allocates this size.  */
	  if (other == NULL && small_refills[class] == 0)
	    {
	      other = pack;
	      pack = NULL;
	    }
	}
      if (other == NULL)
	other = small_pack_get (&small_mine->bins[class], k, &n);
      else if (other->mem[0] != NULL)
	{
	  struct small_pack *full = other;
	  other = small_pack_send (full, MIN (SMALL_RETURN, k->pack), &n, k);
	  back = other == full;
	}
      if (other == NULL)
	{
	  small_return (&mem, 1, k, false);
	  __set_errno (err);
	  return;
	}
      if (pack != NULL)
	pack->next = NULL;
      other->next = pack;
      small_use (s, other, n, k);
      *s->top++ = mem;
      /* These can change the packs of all classes.  */
      if (!back && small_owed != 0 && small_make_room (class))
	;
      else if (!first && --small_skips < 0)
	small_release_idle (mem);
    }
  else
    *s->top++ = mem;
  __set_errno (err);
}

/* Return a block of CLASS, or NULL if small_malloc_slow has to get one.  */
static __always_inline void *
small_malloc (unsigned int class)
{
  struct small_slot *s = &small_slots[class];
  void **top = s->top - 1;
  void *mem = *top;
  if (__glibc_unlikely (mem == NULL))
    return NULL;
  s->top = top;
  __builtin_prefetch (top[-1], 1);
  return mem;
}

static __always_inline void
small_free (void *mem, unsigned int class)
{
  struct small_slot *s = &small_slots[class];
  void **top = s->top;
  if (__glibc_unlikely (top == s->end) || __glibc_unlikely (top[-1] == mem))
    return small_free_slow (mem, class);
  *top = mem;
  s->top = top + 1;
}

/* The rest.  */

/* Give all free slabs back to malloc.c: for malloc_trim, and if there is no
   memory for a block.  Return how many parts there are.  */
static unsigned int
small_give_back (void)
{
  int err = errno;
  if (small_mine != NULL)
    small_flush ();
  unsigned int parts = __atomic_load_n (&small_part_used, __ATOMIC_ACQUIRE);
  for (unsigned int i = 0; i < parts; i++)
    small_empty (small_part (i));
  /* Only now, since a pack can have blocks from the slabs of any part.  */
  for (unsigned int i = 0; i < parts; i++)
    for (unsigned int c = 0; c < SMALL_CLASSES; c++)
      small_free_idle (&small_part (i)->bins[c]);
  __set_errno (err);
  return parts;
}

/* Give free slabs back to malloc.c, for malloc_trim, and the free pages of the
   others to the system.  Return true if there are any.  */
static bool
small_trim (void)
{
  int err = errno;
  bool result = false;
  unsigned int parts = small_give_back ();
  for (unsigned int i = 0; i < parts; i++)
    for (unsigned int c = 0; c < SMALL_CLASSES; c++)
      {
	struct small_bin *bin = &small_part (i)->bins[c];
	small_lock (&bin->lock);
	for (struct small_slab *s = bin->slabs; s != NULL; s = s->next)
	  result |= small_slab_release (s, &small_kinds[c]);
	small_unlock (&bin->lock);
      }
  __set_errno (err);
  return result;
}

/* The bytes in slabs that are not in used blocks, and in *BLOCKS how many free
   blocks there are.  Those that threads have in their packs count as used.  */
static size_t
small_unused (size_t *blocks)
{
  size_t unused = 0;
  *blocks = 0;
  unsigned int parts = __atomic_load_n (&small_part_used, __ATOMIC_ACQUIRE);
  for (unsigned int i = 0; i < parts; i++)
    for (unsigned int c = 0; c < SMALL_CLASSES; c++)
      {
	struct small_bin *bin = &small_part (i)->bins[c];
	const struct small_kind *k = &small_kinds[c];
	small_lock (&bin->lock);
	size_t used = (bin->taken - bin->full_count * k->pack
		       - bin->going_count);
	unused += bin->slab_count * k->pieces * SMALL_PIECE - used * k->size;
	*blocks += bin->slab_count * k->blocks - used;
	small_unlock (&bin->lock);
      }
  return unused;
}

/* For fork in a program with several threads.  */

static void
small_fork_lock (void)
{
  hymalloc_lock (&small_parts_lock);
  for (unsigned int i = 0; i < small_part_used; i++)
    for (unsigned int c = 0; c < SMALL_CLASSES; c++)
      hymalloc_lock (&small_part (i)->bins[c].lock);
  hymalloc_lock (&small_meta_lock);
}

static void
small_fork_unlock (void)
{
  hymalloc_unlock (&small_meta_lock);
  for (unsigned int i = 0; i < small_part_used; i++)
    for (unsigned int c = 0; c < SMALL_CLASSES; c++)
      hymalloc_unlock (&small_part (i)->bins[c].lock);
  hymalloc_unlock (&small_parts_lock);
}

/* In the child, which has only the calling thread.  The blocks in the packs of
   the others are lost.  */
static void
small_fork_child (void)
{
  small_meta_lock = 0;
  for (unsigned int i = 0; i < small_part_used; i++)
    {
      small_part (i)->users = small_part (i) == small_mine;
      for (unsigned int c = 0; c < SMALL_CLASSES; c++)
	small_part (i)->bins[c].lock = 0;
    }
  small_parts_lock = 0;
}

/* The other functions of the API, for blocks of this file.  */

/* As realloc, for the block MEM from a slab of KIND, where BYTES is not 0.  */
static void * __attribute_noinline__
small_realloc (void *mem, unsigned int kind, size_t bytes)
{
  size_t size = small_size (kind);
  /* TO LEARN: 1/2, and 1/4 below.  Estimates: a block that shrinks to more
     than half of its size stays, and one that grows gets a quarter more, so
     that at most that much is wasted.  The same on all machines.  From:
     whether blocks that have grown do so again.  */
  if (bytes <= size && (bytes > size / 2 || kind == 1))
    return mem;
  int err = errno;
  /* If it grows in small steps, do not copy it each time.  */
  void *new = malloc (bytes > size ? MAX (bytes, size + size / 4) : bytes);
  if (new == NULL && bytes > size)
    new = malloc (bytes);
  if (new == NULL)
    {
      if (bytes > size)
	return NULL;
      __set_errno (err);
      return mem;
    }
  memcpy (new, mem, MIN (size, bytes));
  small_free (mem, kind - 1);
  __set_errno (err);
  return new;
}

/* Return a block of BYTES, from 1 to SMALL_MAX, at a multiple of ALIGNMENT, or
   NULL to have it allocated by malloc.c.  */
static void *
small_memalign (size_t alignment, size_t bytes)
{
  if (alignment > SMALL_MAX || !powerof2 (alignment) || alignment == 0)
    return NULL;
  /* The size of this class is a multiple of ALIGNMENT, and so are its blocks:
     between two powers of 2, either all sizes are multiples of it, or all
     multiples of it are sizes.  */
  unsigned int class = small_class (ALIGN_UP (bytes, alignment));
  void *mem = small_malloc (class);
  return mem != NULL ? mem : small_malloc_slow (class);
}
