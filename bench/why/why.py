# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""why.py SOURCE WORK [OTHER=LIBRARY...]

Tell what the slowest calls of the loads of calls.c do.  Builds a copy of the
library in SOURCE in the new directory WORK in which small.c notes which of
its slow ways a call takes, and a copy of calls.c that asks for that after
each call.  The notes cost little time, but some: compare the times with those
of calls.c only roughly.  For the other libraries only the times are shown."""
import os
import re
import shutil
import subprocess
import sys

source, work = map(os.path.abspath, sys.argv[1:3])
others = [a.split('=', 1) for a in sys.argv[3:]]
shutil.copytree(source + '/src', work + '/src')
shutil.copy(source + '/Makefile', work)


def edit(path, changes):
    text = open(path).read()
    for old, new in changes:
        assert text.count(old) == 1, (path, old, text.count(old))
        text = text.replace(old, new)
    open(path, 'w').write(text)


# The name of an event, and the text in small.c after which it is noted.
events = [
    ('slow-malloc', '''small_malloc_slow (unsigned int class)
{
'''), ('slow-free', '''small_free_slow (void *mem, unsigned int class)
{
'''), ('exchange', '''	  bin->empty = empty->next;
	  pack->next = bin->full;
'''), ('send-back', '''	    break;
	  small_pack_put (bin, empty);
	}
    }
'''), ('return', '''  mchunkptr gone[SMALL_RETURN];
  unsigned int gone_count = 0;
'''), ('make-room', '''small_make_room (unsigned int class)
{
'''), ('clock', '''small_release_idle (void *mem)
{
'''), ('relax', '''small_relax (uint64_t now)
{
'''), ('drain', '''  small_unlock (&bin->lock);
  if (n > 0)
    {
'''), ('arena', '''small_release_arena (mstate av)
{
'''), ('ended', '''small_release_ended (uint64_t now)
{
'''), ('new-slab', '''small_slab_new (struct small_bin *bin, unsigned int class)
{
'''), ('slab-gone', '''small_slab_remove (struct small_bin *bin, struct small_slab *slab)
{
'''), ('wait', '''small_lock_wait (hymalloc_lock_t *lock)
{
'''), ('take', '''	    const struct small_kind *k)
{
  unsigned int n = 0;
'''), ('other-part', '''		  struct small_pack *other, unsigned int *n)
{
'''), ('new-pack', '''small_pack_new (const struct small_kind *k)
{
'''), ('own-pack', '''  if (SMALL_SEEN (s->top) == small_seen[c] && s->end != SMALL_NO_PACK)
    {
''')]
small = work + '/src/small.c'
edit(small, [('''  small_unlock (&bin->lock);
  if (n > 0)
    small_return (mem, n, k, spare);
''', '''  small_unlock (&bin->lock);
  if (n > 0)
    {
    small_return (mem, n, k, spare);
    }
''')])
edit(small, [(text, f'{text}  small_event |= 1U << {i};\n')
             for i, (_, text) in enumerate(events)])
edit(small, [('static void *small_no_pack[1];\n', '''static void *small_no_pack[1];
static __thread unsigned int small_event attribute_tls_model_ie;
unsigned int hymalloc_event (void)
  __attribute__ ((visibility ("default")));
unsigned int
hymalloc_event (void)
{
  unsigned int e = small_event;
  small_event = 0;
  return e;
}
''')])
subprocess.run(['make', '-C', work, 'libhymalloc.so'], check=True,
               stdout=subprocess.DEVNULL)

program = work + '/calls.c'
shutil.copy(source + '/bench/programs/calls.c', program)
edit(program, [('''struct calls
{
''', '''enum { KINDS = 200 };
struct kind
{
  unsigned int event;
  unsigned int bin[BINS];
};
extern unsigned int hymalloc_event (void) __attribute__ ((weak));

struct calls
{
  int kinds;
  struct kind kind[KINDS];
'''), ('''  c->bin[bin_of (ns)]++;
''', '''  c->bin[bin_of (ns)]++;
  unsigned int e = hymalloc_event != NULL ? hymalloc_event () : 0;
  int i = 0;
  while (i < c->kinds && c->kind[i].event != e)
    i++;
  if (i == c->kinds)
    {
      if (i == KINDS)
	abort ();
      c->kind[c->kinds++].event = e;
    }
  c->kind[i].bin[bin_of (ns)]++;
'''), ('''  round_of (me, a, u, u, 300000000);
''', '''  round_of (me, a, u, u, atol (getenv ("BEFORE")) * 1000000);
'''), ('''  printf ("\\n");
  return 0;
''', '''  printf ("\\n");
  for (int f = 0; f < 2; f++)
    for (int i = 0; i < threads; i++)
      {
	struct calls *c = f ? &w[i].f : &w[i].m;
	for (int k = 0; k < c->kinds; k++)
	  for (int b = 0; b < BINS; b++)
	    if (c->kind[k].bin[b] != 0)
	      printf ("%d %u %.0f %u\\n", f, c->kind[k].event, bin_value (b),
		      c->kind[k].bin[b]);
      }
  return 0;
''')])
subprocess.run(['gcc', '-O2', '-Wall', '-fno-builtin', '-pthread', '-o',
                work + '/calls', program], check=True)


def names(e):
    return ' '.join(n for i, (n, _) in enumerate(events) if e >> i & 1) or '-'


for mode, threads, before in [('tiny', 1, 300), ('tiny', 1, 5000),
                              ('tiny', 4, 300), ('tiny', 4, 5000),
                              ('mix', 1, 300), ('burst', 4, 300)]:
    for name, lib in [('new', work + '/libhymalloc.so')] + others:
        calls = [{}, {}]
        for seed in range(1, 6):
            out = subprocess.run(
                [work + '/calls', mode, str(threads), str(seed)], check=True,
                capture_output=True, text=True,
                env={'LD_PRELOAD': os.path.abspath(lib),
                     'BEFORE': str(before)}).stdout.splitlines()
            for line in out[1:]:
                f, e, ns, n = map(int, line.split())
                calls[f][e, ns] = calls[f].get((e, ns), 0) + n
        for f, what in enumerate(('malloc', 'free')):
            total = sum(calls[f].values())
            print(f'\n{mode} {threads}, {before} ms before, {name}, {what}: '
                  f'{total} calls')
            for one_in in (100, 1000, 10000):
                # The slowest calls, and what they did.
                left, slow, at = total // one_in, {}, 0
                for (e, ns), n in sorted(calls[f].items(),
                                         key=lambda x: -x[0][1]):
                    n = min(n, left)
                    left -= n
                    c, t = slow.get(e, (0, 0))
                    slow[e] = c + n, t + n * ns
                    if left == 0:
                        at = ns
                        break
                print(f'  slowest 1 in {one_in}: from {at} ns')
                if name != 'new':
                    continue
                top = sorted(slow.items(), key=lambda x: -x[1][0])[:7]
                for e, (c, t) in top:
                    print(f'    {100 * c / (total // one_in):5.1f}% '
                          f'mean {t / c:7.0f} ns  {names(e)}')
            if name == 'new':
                print('  all calls by what they did:')
                kinds = {}
                for (e, ns), n in calls[f].items():
                    c, t = kinds.get(e, (0, 0))
                    kinds[e] = c + n, t + n * ns
                for e, (c, t) in sorted(kinds.items(),
                                        key=lambda x: -x[1][0])[:10]:
                    print(f'    1 in {total / c:9.0f} mean {t / c:7.0f} ns  '
                          f'{names(e)}')
