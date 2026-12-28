# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""mutants.py always|other: check that tst-huge-block notices mistakes.  Each of
these changes makes the placement of large blocks in malloc.c wrong.  Builds a
library with each in build/mutants and runs the test with it, which has to fail.
"always" are those for a system that always uses huge pages, and "other" those for
one that does not."""
import os
import re
import shutil
import signal
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

FILE = 'src/glibc/malloc/malloc.c'
ALWAYS = {
    'header in the huge page': (
        '-((uintptr_t) mm + front + pagesize) % huge',
        '-((uintptr_t) mm + front) % huge'),
    'start is not cut off': (
        '__munmap (mm, before)', '0'),
    'end is not cut off': (
        '__munmap (mm + before + all, extra - before)', '0'),
    'a page too much is cut off': (
        '__munmap (mm + before + all, extra - before)',
        '__munmap (mm + before + all - pagesize, extra - before)'),
    'lost prefix on failure': ('kept = before;', 'kept = 0;'),
    'lost suffix on failure': ('all += extra - before;', 'all += 0;'),
    'shrink keeps a whole page in the cache': (
        'size + mmap_base_offset (p) < mp_.tcache_max_bytes',
        'size < mp_.tcache_max_bytes'),
    'shrink mistakes data for padding': (
        'front > ALIGN_UP (mmap_room (whole), pagesize)', 'false'),
    'all blocks start at the same place': (
        '% (room / MMAP_STEP + 1) * MMAP_STEP', '* 0'),
    'blocks only differ in whole pages': (
        '#define MMAP_STEP (9 * 64)', '#define MMAP_STEP 4096'),
    'realloc does not look at the start in the mapping': (
        'whole != 0 && new_size <= total_size\n', 'whole != 0\n'),
    'all blocks have places of their own': (
        'atomic_load_relaxed (&mp_.n_mmaps) < mp_.n_mmaps_max / 2', 'true'),
    'free only knows few starts': (
        '  if (__glibc_unlikely ((block | total_size) & (pagesize - 1)) != 0\n'
        '      || __glibc_unlikely ((mem & MALLOC_ALIGN_MASK) != 0))\n'
        '    malloc_printerr ("munmap',
        '  if (!powerof2 (mem & (pagesize - 1)) && mem % 64 != 16)\n'
        '    malloc_printerr ("munmap'),
    'the chunk starts at the first page': (
        '      *offset += front - place + kept;\n', ''),
    'a block without huge pages does not grow': (
        '!is_hp && whole != 0 && new_size <= total_size\n\t  && whole ==',
        '!is_hp && whole =='),
    'the pages in front are not counted': (
        '      *size = all + kept;\n', ''),
    'errno is changed': (
        '__set_errno (err);\n  return mm;', 'return mm;'),
    'half is rounded up too': (
        'rest <= huge / 2))\n    return 0;', 'rest < huge / 2))\n    return 0;'),
    'one huge page is too small': (
        'size - pagesize < huge\n', 'size - pagesize <= huge\n'),
    'less than a huge page is rounded up': (
        'size - pagesize < huge\n', 'size - pagesize < huge / 2\n'),
    'size is not rounded up': (
        '= rest == 0 ? size : size + huge - rest;', '= size;'),
    'the threshold is not learned': (
        'whole - CHUNK_HDR_SZ > DEFAULT_MMAP_THRESHOLD_MAX', 'whole == 0'),
    'no second try without the boundary': (
        '  if (mm == MAP_FAILED)\n    mm = (char *) MMAP',
        '  if (extra_flags != 0 || size < MMAP_PLACE_MIN)\n'
        '    mm = (char *) MMAP'),
    'the second try is as large': (
        '      mm = mmap_place (&size, &padding, pagesize, whole);\n',
        '      mm = mmap_place (&size, &padding, pagesize, whole);\n'
        '      if (whole != 0)\n\tsize = MAX (size, whole);\n'),
    'realloc always asks for the same': (
        '\n      || (!is_hp && whole != 0 && new_size <= total_size\n'
        '\t  && whole == total_size - front && mmap_gets_huge ()))', ')'),
    'realloc maps whole huge pages': (
        '  /* No need to remap if the number of pages does not change, or',
        '  if (!is_hp && whole != 0)\n    new_size = offset + whole;\n'
        '  new_size = ALIGN_UP (new_size, pagesize);\n'
        '  /* No need to remap if the number of pages does not change, or'),
    'blocks are not at boundaries': (
        'return m == thp_mode_always;', 'return false;'),
    'blocks are too large to learn the threshold from': (
        '  if (block - CHUNK_HDR_SZ <= DEFAULT_MMAP_THRESHOLD_MAX)\n', '  if (0)\n'),
    'small blocks have places too': (
        'size >= MMAP_PLACE_MIN)\n', 'size >= MMAP_PLACE_MIN / 2)\n'),
}
OTHER = {
    'all blocks are at boundaries': (
        'return m == thp_mode_always;', 'return true;'),
    'realloc keeps blocks as if they were at boundaries': (
        'whole == total_size - front && mmap_gets_huge ()',
        'whole >= total_size - front - pagesize'),
    'all blocks start at the same place': ALWAYS[
        'all blocks start at the same place'],
    'the chunk starts at the first page': ALWAYS[
        'the chunk starts at the first page'],
    'the pages in front are not counted': ALWAYS[
        'the pages in front are not counted'],
    'no second try without another place': ALWAYS[
        'no second try without the boundary'],
    'blocks are too large to learn the threshold from': ALWAYS[
        'blocks are too large to learn the threshold from'],
}
MUTANTS = {'always': ALWAYS, 'other': OTHER}[sys.argv[1]]


def run(name):
    old, new = MUTANTS[name]
    text = Path(FILE).read_text()
    assert text.count(old) == 1, f'{name}: found {text.count(old)} times'
    top = Path('build/mutants') / sys.argv[1] / name.replace(' ', '-')
    shutil.rmtree(top, ignore_errors=True)
    top.mkdir(parents=True)
    shutil.copytree('src', top / 'src')
    shutil.copy('Makefile', top)
    (top / FILE).write_text(text.replace(old, new))
    subprocess.run(['make', 'libhymalloc.so'], cwd=top, check=True,
                   capture_output=True)
    p = subprocess.run(
        ['build/tst-huge-block'], capture_output=True, text=True, timeout=300,
        env={'LD_PRELOAD': str((top / 'libhymalloc.so').resolve())})
    # Only a failed part counts.  A dead test driver or a missing library
    # says nothing about this particular change.
    failures = re.findall(r'^(.+) has status (\d+)$', p.stdout, re.M)
    exits = {part: os.waitstatus_to_exitcode(int(status))
             for part, status in failures}
    allowed = {1}
    if name == 'a page too much is cut off':
        allowed.add(-signal.SIGSEGV)
    if name == 'free only knows few starts':
        allowed.add(-signal.SIGABRT)
    ok = (p.returncode == 1 and bool(exits)
          and set(exits.values()) <= allowed and 'unsupported:' not in p.stdout)
    if name in ('lost prefix on failure', 'lost suffix on failure'):
        ok = ok and exits == {'cut_failure': 1}
    if name == 'shrink keeps a whole page in the cache':
        ok = ok and exits.get('shrink_to_small') == 1
    if name == 'shrink mistakes data for padding':
        ok = ok and exits.get('shrink_at_boundary') == 1
    details = '; '.join(f'{part}: {code}' for part, code in exits.items())
    if not ok:
        details += f' driver={p.returncode}\n{p.stdout[-1200:]}{p.stderr[-1200:]}'
    return ok, details


missed = 0
with ThreadPoolExecutor(4) as pool:
    for name, (ok, parts) in zip(MUTANTS, pool.map(run, MUTANTS)):
        print(f'{"noticed" if ok else "MISSED"}: {name}: {parts}')
        missed += not ok
sys.exit(missed != 0)
