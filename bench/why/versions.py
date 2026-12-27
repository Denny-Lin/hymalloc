# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""versions.py SET SOURCE BIN BENCH OUT NAME=LIBRARY...

Compare the library of the tree SOURCE, "new", with versions of it in which one
thing of small.c is different, and with each LIBRARY.  The times of programs go
to OUT and those of single calls to OUT/calls, for combine.py.  BENCH is
mimalloc-bench/bench.

SET is "class": ways to find the class of a block, in programs with nearly only
small blocks (cfrac) and with random sizes; or "burst": get the next block into
the cache when malloc begins with another pack too.  In that set, OUT/alone has
the times of malloc without those of the first use of the block."""
import os
import re
import shutil
import subprocess
import sys

which, source, bin_dir, bench, out = sys.argv[1:6]
others = sys.argv[6:]


def class_of(size):
    n = size - 1
    shift = (n | 128).bit_length() - 4
    return ((shift - 4) << 3) + (n >> shift)


def table(limit):
    """With a table for blocks of up to LIMIT bytes."""
    values = [class_of(16 * i + 16) for i in range(limit // 16)]
    assert all(class_of(b) == values[(b - 1) >> 4] for b in range(1, limit + 1))
    return [('''static __always_inline unsigned int
small_class (size_t bytes)
{
  size_t n = bytes - 1;
''', f'''static const uint8_t small_classes[{len(values)}]
  __attribute__ ((aligned (64))) = {{ {', '.join(map(str, values))} }};
static __always_inline unsigned int
small_class (size_t bytes)
{{
  size_t n = bytes - 1;
  if (__glibc_likely (n < {limit}))
    return small_classes[n >> 4];
''')]


sets = {
    'class': {
        'versions': {
            'bsr': [('''  unsigned int shift = 60 - __builtin_clzl (n | 128);
  return ((shift - 4) << 3) + (n >> shift);
''', '''  unsigned int shift = (__builtin_clzl (n | 128) ^ 63) - 3;
  return ((shift - 4) << 3) + (n >> shift);
''')],
            'table1k': table(1024),
            'table4k': table(4096),
        },
        'programs': 'cfrac,alloc-test1,larsonN',
        'loads': [('tiny', 1), ('mix', 1)],
    },
    'burst': {
        'versions': {
            'next': [('''static void * __attribute_noinline__
small_malloc_slow (unsigned int class)
{
''', '''static __always_inline void *
small_first (struct small_slot *s)
{
  void **top = s->top - 1;
  void *mem = *top;
  s->top = top;
  __builtin_prefetch (top[-1], 1);
  return mem;
}

static void * __attribute_noinline__
small_malloc_slow (unsigned int class)
{
'''), ('''      small_use (s, other, k->pack, k);
      return *--s->top;
''', '''      small_use (s, other, k->pack, k);
      return small_first (s);
'''), ('''  return n > 0 ? *--s->top : NULL;
''', '''  return n > 0 ? small_first (s) : NULL;
''')],
        },
        'programs': 'larsonN,alloc-test1',
        'loads': [('burst', 4), ('burst', 1), ('mix', 4), ('peak', 4)],
    },
}
chosen = sets[which]


def edit(path, changes):
    text = open(path).read()
    for old, new in changes:
        assert text.count(old) == 1, (path, old, text.count(old))
        text = text.replace(old, new)
    open(path, 'w').write(text)


arms = [f'new={source}/libhymalloc.so', f'same={source}/libhymalloc.so', *others]
for name, changes in chosen['versions'].items():
    tree = f'versions/{name}'
    shutil.copytree(f'{source}/src', f'{tree}/src')
    shutil.copy(f'{source}/Makefile', tree)
    edit(f'{tree}/src/small.c', changes)
    # Also the objects, which are older than what has just changed.
    subprocess.run(['make', '-C', tree, 'clean', 'libhymalloc.so'], check=True,
                   stdout=subprocess.DEVNULL)
    arms.append(f'{name}={tree}/libhymalloc.so')

text = open('bench/programs/calls.py').read()
text, n = re.subn(r'^loads = \[.*?\]$', f'loads = {chosen["loads"]!r}', text,
                  flags=re.M | re.S)
assert n == 1
with open('versions/calls.py', 'w') as f:
    f.write(text)


def run(args, folder, **env):
    os.makedirs(folder, exist_ok=True)
    with open(f'{folder}/output', 'w') as o, open(f'{folder}/errors', 'w') as e:
        subprocess.run([sys.executable, *args], check=True, stdout=o, stderr=e,
                       env=dict(os.environ, **env))


run(['versions/calls.py', bin_dir, '12', '7702', *arms], f'{out}/calls')
if which == 'burst':
    shutil.copy('bench/programs/calls.c', 'versions/calls.c')
    edit('versions/calls.c', [('''  if (p == NULL)
    abort ();
''', '''  if (mode != LARGE)
    note (c, now () - t);
  if (p == NULL)
    abort ();
'''), ('''    memset (p, 1, n);
  note (c, now () - t);
''', '''    memset (p, 1, n);
  if (mode == LARGE)
    note (c, now () - t);
''')])
    os.makedirs('versions/alone')
    subprocess.run(['gcc', '-O2', '-Wall', '-Wextra', '-Werror', '-fno-builtin',
                    '-pthread', '-o', 'versions/alone/calls',
                    'versions/calls.c'], check=True)
    run(['versions/calls.py', 'versions/alone', '12', '7703', *arms],
        f'{out}/alone')
run(['bench/programs/run.py', bench, bin_dir, '12', '7701', '4', *arms], out,
    TESTS=chosen['programs'])
