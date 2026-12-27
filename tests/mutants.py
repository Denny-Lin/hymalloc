# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""mutants.py: check that tst-huge-block notices mistakes.  Each of these
changes makes the placement of large blocks in malloc.c wrong.  Builds a library
with each in build/mutants and runs the test with it, which has to fail."""
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

FILE = 'src/glibc/malloc/malloc.c'
MUTANTS = {
    'header in the huge page': (
        '-((uintptr_t) mm + front + pagesize) % huge',
        '-((uintptr_t) mm + front) % huge'),
    'start is not cut off': (
        '__munmap (mm, before);', ';'),
    'end is not cut off': (
        '__munmap (mm + before + all, extra - before);', ';'),
    'a page too much is cut off': (
        '__munmap (mm + before + all, extra - before);',
        '__munmap (mm + before + all - pagesize, extra - before);'),
    'all blocks start at the same place': (
        '% (*size / 64 / MMAP_STEP) * MMAP_STEP', '* 0'),
    'blocks only differ in whole pages': (
        '#define MMAP_STEP (9 * 64)', '#define MMAP_STEP 4096'),
    'realloc does not look at the start in the mapping': (
        'whole != 0 && new_size <= total_size\n', 'whole != 0\n'),
    'all blocks have places of their own': (
        ' && mp_.n_mmaps < mp_.n_mmaps_max / 2\n', '\n'),
    'free only knows few starts': (
        '  if (__glibc_unlikely ((block | total_size) & (pagesize - 1)) != 0\n'
        '      || __glibc_unlikely ((mem & MALLOC_ALIGN_MASK) != 0))\n'
        '    malloc_printerr ("munmap',
        '  if (!powerof2 (mem & (pagesize - 1)) && mem % 64 != 16)\n'
        '    malloc_printerr ("munmap'),
    'the chunk starts at the first page': (
        '      *offset += front - place;\n', ''),
    'a block without huge pages does not grow': (
        '!is_hp && whole != 0 && new_size <= total_size\n\t  && whole ==',
        '!is_hp && whole =='),
    'the pages in front are not counted': (
        '      *size = all;\n', ''),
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
    'the header has the smaller size': (
        '\tsize = whole;\n', '\t;\n'),
    'no second try without the boundary': (
        '  if (mm == MAP_FAILED)\n    mm = (char *) MMAP',
        '  if (whole == 0)\n    mm = (char *) MMAP'),
    'the second try is as large': (
        '      if (mm != MAP_FAILED)\n\tsize = whole;\n', '      size = whole;\n'),
    'realloc always asks for the same': (
        '\n      || (!is_hp && whole != 0 && new_size <= total_size\n'
        '\t  && whole == total_size - front))', ')'),
    'realloc maps whole huge pages': (
        '  /* No need to remap if the number of pages does not change, or',
        '  if (!is_hp && whole != 0)\n    new_size = offset + whole;\n'
        '  new_size = ALIGN_UP (new_size, pagesize);\n'
        '  /* No need to remap if the number of pages does not change, or'),
}


def run(name):
    old, new = MUTANTS[name]
    text = Path(FILE).read_text()
    assert text.count(old) == 1, f'{name}: found {text.count(old)} times'
    top = Path('build/mutants') / name.replace(' ', '-')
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
    lines = (p.stdout + p.stderr).splitlines()
    return p.returncode, '; '.join(x for x in lines if 'has status' in x)


missed = 0
with ThreadPoolExecutor(4) as pool:
    for name, (status, parts) in zip(MUTANTS, pool.map(run, MUTANTS)):
        # 77 is "unsupported": it did not look.
        print(f'{"MISSED" if status in (0, 77) else "noticed"}: {name}: {parts}')
        missed += status in (0, 77)
sys.exit(missed != 0)
