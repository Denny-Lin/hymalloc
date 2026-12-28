# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""adapt.py layout|counters|cycle|prefetch|target|apps ROUNDS SEED OUT

Build temporary, independently changed copies to identify the causes of
the random-read and first-use costs.  None is a selected product policy.
The current library and an identical control are included in every run.
"""
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

kind, rounds, seed, output = sys.argv[1:5]
rounds, seed = int(rounds), int(seed)
if kind not in ('layout', 'counters', 'cycle', 'prefetch', 'target', 'apps') or rounds <= 0 or rounds % 2:
    sys.exit('need layout, counters, cycle, prefetch, target or apps, and positive even rounds')
out = Path(output).resolve()
out.mkdir(parents=True, exist_ok=True)
work = Path('build/adapt') / kind
work.mkdir(parents=True, exist_ok=True)
malloc = 'src/glibc/malloc/malloc.c'
small = 'src/small.c'


def edit(text, old, new):
    if text.count(old) != 1:
        sys.exit(f'expected one occurrence: {old!r}')
    return text.replace(old, new)


def variant(name, file, changes):
    tree = work / name
    tree.mkdir()
    shutil.copytree('src', tree / 'src')
    shutil.copy('Makefile', tree)
    text = (tree / file).read_text()
    for old, new in changes:
        text = edit(text, old, new)
    (tree / file).write_text(text)
    subprocess.run(['make', '-C', str(tree), 'libhymalloc.so'], check=True)
    lib = (tree / 'libhymalloc.so').resolve()
    # These check the public API, without requiring a particular placement.
    for test in ('tst-api', 'tst-memalign-perturb', 'tst-threads'):
        for mode in ('0', '1000'):
            subprocess.run([str(Path('build') / test)], check=True, timeout=120,
                           env=os.environ | {'LD_PRELOAD': str(lib),
                                'GLIBC_TUNABLES': f'glibc.malloc.trim_overhead={mode}'})
    return f'{name}={lib}'


arms = [f'current={Path("libhymalloc.so").resolve()}',
        f'same={Path("libhymalloc.so").resolve()}']
if kind in ('layout', 'counters', 'cycle'):
    # Only change ordinary-page mappings.  Whole-huge-page mappings retain
    # their existing layout, including the header page and failure accounting.
    offset = '      *offset += front - place + kept;'
    # Keep the mapping sizes, and vary only the ordinary page's start.
    # Alignment-sized lanes are an ABI property, not a CPU-model selection.
    def phase_variant(name, expression):
        index = ('      size_t index = place / MMAP_STEP;\n'
                 if 'index' in expression else '')
        return variant(name, malloc, [(offset,
            index +
            '      size_t lane = front - place;\n'
            '      if (whole == 0 && front != 0)\n'
            f'        lane = {expression};\n'
            '      *offset += lane + kept;')])
    arms += [
        f'plain={Path("last/libhymalloc.so").resolve()}',
        variant('unpaired', malloc, [(offset,
            '      size_t index = place / MMAP_STEP;\n'
            '      size_t phase = ((index ^ (index >> 1)) * MMAP_STEP) % pagesize;\n'
            '      *offset += (whole == 0 ? (pagesize - phase) % pagesize\n'
            '\t\t\t  : front - place) + kept;')]),
    ]
    if kind == 'cycle':
        counter = ('  size_t place = atomic_fetch_add_relaxed (&count, 1)\n'
                   '\t\t % (room / MMAP_STEP + 1) * MMAP_STEP;')
        ordinal = ('  unsigned int ordinal = atomic_fetch_add_relaxed (&count, 1);\n'
                   '  size_t place = ordinal % (room / MMAP_STEP + 1) * MMAP_STEP;')
        for name, phase in [
                ('global-linear', '          phase = index;\n'),
                ('cycle-gray', '          phase = index ^ (index >> 1);\n'),
                ('cycle-reverse',
                 '          for (size_t bit = period >> 1; bit != 0;\n'
                 '               bit >>= 1, index >>= 1)\n'
                 '            if (index & 1)\n              phase |= bit;\n')]:
            multiplier = 'unit' if name == 'cycle-reverse' else 'MMAP_STEP'
            body = ('      size_t lane = front - place;\n'
                    '      if (whole == 0 && front != 0)\n        {\n'
                    '          size_t unit = MMAP_STEP & -MMAP_STEP;\n'
                    '          size_t period = pagesize / unit;\n'
                    '          size_t index = ordinal % period, phase = 0;\n'
                    + phase
                    + f'          lane = (pagesize - phase * {multiplier} % pagesize) % pagesize;\n'
                    '        }\n'
                    '      *offset += lane + kept;')
            arms.append(variant(name, malloc, [(counter, ordinal), (offset, body)]))
        arms.append(phase_variant('mapped-page',
            '(((uintptr_t) mm / pagesize) * MMAP_STEP) % pagesize'))
    elif kind == 'counters':
        arms += [
            phase_variant('mapped-page',
                '(((uintptr_t) mm / pagesize) * MMAP_STEP) % pagesize'),
            phase_variant('mixed-page',
                '((((uintptr_t) mm / pagesize) ^ index) * MMAP_STEP) % pagesize'),
        ]
        signature = ('mmap_place (size_t *size, size_t *offset, size_t pagesize, size_t whole)',
                     'mmap_place (size_t *size, size_t *offset, size_t pagesize, size_t whole,\n'
                     '            size_t need)')
        call = ('mmap_place (&size, &padding, pagesize, whole);',
                'mmap_place (&size, &padding, pagesize, whole,\n'
                '                       nb + padding + CHUNK_HDR_SZ);')
        extent = ('  size_t front = ALIGN_UP (place, pagesize), all = front + block;',
                  '  size_t lane = ALIGN_UP (place, pagesize) - place;\n'
                  '  size_t front = ALIGN_UP (place, pagesize);\n'
                  '  if (whole == 0)\n'
                  '    {\n'
                  '      size_t room = ALIGN_DOWN (block - need, MALLOC_ALIGNMENT);\n'
                  '      lane %= room + MALLOC_ALIGNMENT;\n'
                  '      front = 0;\n'
                  '    }\n'
                  '  size_t all = front + block;')
        arms.append(variant('slack', malloc, [
            signature, call, extent, (offset, '      *offset += lane + kept;')]))
        for arm in arms:
            name, lib = arm.split('=', 1)
            subprocess.run(['./slack', name], check=True, timeout=120,
                env=os.environ | {'LD_PRELOAD': lib,
                    'GLIBC_TUNABLES': 'glibc.malloc.mmap_threshold=131072'})
    else:
        arms += [
        phase_variant('address',
            '(((uintptr_t) mm / pagesize ^ index)\n'
            '                % (pagesize / MALLOC_ALIGNMENT)) * MALLOC_ALIGNMENT'),
        phase_variant('aligned-step',
            '((index ^ (index >> 1))\n'
            '                * (MMAP_STEP + MALLOC_ALIGNMENT)) % pagesize'),
        phase_variant('lane',
            '(front - place + (index & 1) * MALLOC_ALIGNMENT) % pagesize'),
        ]
    loads = [('sum', 4 << 20, 64, 2), ('sum', 4 << 20, 128, 1),
             ('random', 4 << 20, 64, 30), ('random', 4 << 20, 128, 30),
             ('sum', 5 << 20, 32, 3), ('random', 5 << 20, 32, 30),
             ('random', 8000000, 32, 30), ('triad', 4 << 20, 24, 8),
             ('triad', 4 << 20, 96, 2), ('fixed', 4 << 20, 64, 2),
             ('fixed', 3 * (1 << 20) + (1 << 20) // 10, 64, 2),
             ('part', 4 << 20, 64, 10),
             ('sum', 8000000, 32, 2), ('sum', 16 << 20, 32, 1),
             ('sum', 4 << 20, 8, 16), ('random', 4 << 20, 8, 30),
             ('sum', 6000000, 32, 3)]
    if kind == 'counters':
        loads = [('sum', 4 << 20, 64, 2), ('sum', 4 << 20, 128, 1),
                 ('random', 4 << 20, 64, 30), ('random', 4 << 20, 128, 30),
                 ('sum', 5 << 20, 32, 3), ('sum', 6000000, 32, 3),
                 ('sum', 8000000, 32, 2), ('random', 8000000, 32, 30)]
    runner = Path('bench/why/blocks.py').read_text()
    start = runner.index('loads = ')
    end = runner.index('rng = random.Random(seed)')
    runner = runner[:start] + f'loads = {loads!r}\n' + runner[end:]
    script = work / 'blocks.py'
    script.write_text(runner)
    binary = './blocks'
    (out / 'intervention.json').write_text(json.dumps({
        'changed': 'only mappings for which whole == 0',
        'host_thp_mode': Path('/sys/kernel/mm/transparent_hugepage/enabled').read_text().strip(),
        'always_negative_controls': [
            '4 MiB, 8000000 bytes, and 3.1 MiB retain whole-huge-page layouts'],
        'always_active_cases': [
            '5 MiB uses at most half of the last huge page, so whole == 0'],
    }, indent=2) + '\n')
    for arm in arms:
        name, lib = arm.split('=', 1)
        for mib in (4, 5):
            p = subprocess.run(
                ['./places', str(mib << 20), '64'], check=True, capture_output=True,
                text=True, env=os.environ | {'LD_PRELOAD': lib,
                      'HYMALLOC_VERBOSE': '1',
                      'GLIBC_TUNABLES': 'glibc.malloc.mmap_threshold=131072'})
            if p.stderr.count('release budget 1.0%') != 1 or 'ERROR: ld.so' in p.stderr:
                sys.exit(f'{name}: {p.stderr}')
            (out / f'places-{name}-{mib}M').write_text(p.stdout)
else:
    # A measured cache-line size, with the ABI alignment as a safe fallback.
    line_state = ('static struct small_kind small_kinds[SMALL_CLASSES];',
        'static struct small_kind small_kinds[SMALL_CLASSES];\n'
        '/* TO LEARN: this diagnostic reads the hardware line size.  The ABI\n'
        '   alignment is only a safe fallback when it is unavailable. */\n'
        'static size_t small_prefetch_line = MALLOC_ALIGNMENT;')
    line_init = ('small_setup (void)\n{',
        'small_setup (void)\n{\n'
        '  int saved_errno = errno;\n'
        '  long line = sysconf (_SC_LEVEL1_DCACHE_LINESIZE);\n'
        '  if (line > 0)\n    small_prefetch_line = line;\n'
        '  __set_errno (saved_errno);')
    first = '  __builtin_prefetch (top[-1], 1);'
    wide = ('  void *next = top[-1];\n'
        '  __builtin_prefetch (next, 1);\n'
        '  if (next != NULL)\n'
        '    for (size_t off = small_prefetch_line;\n'
        '         off < MIN (small_kinds[class].size, GLRO (dl_pagesize));\n'
        '         off += small_prefetch_line)\n'
        '      __builtin_prefetch ((char *) next + off, 1);')
    function = Path(small).read_text()
    start = function.index('static struct small_pack *\nsmall_other_part (')
    end = function.index('/* As small_malloc_slow,', start)
    donor_old = function[start:end]
    donor_new = donor_old.replace('small_part_next', 'small_donor[class]')
    arms += [
        f'old={Path("old/libhymalloc.so").resolve()}',
        variant('no-prefetch', small, [(first, '')]),
    ]
    if kind in ('prefetch', 'apps'):
        arms.append(variant('wide', small, [line_state, line_init, (first, wide)]))
    else:
        # A single prefetch, as in current.  An integer address also permits
        # the empty pack's NULL sentinel without NULL pointer arithmetic.
        for name, position in [('last', 'size - 1'), ('middle', 'size / 2')]:
            arms.append(variant(name, small, [(first,
                '  size_t size = small_kinds[class].size;\n'
                '  uintptr_t target = (uintptr_t) top[-1] + ' + position + ';\n'
                '  __builtin_prefetch ((void *) target, 1);')]))
    arms += [variant('donor', small, [
            ('static __thread uint8_t small_refills[SMALL_CLASSES] attribute_tls_model_ie;',
             'static __thread uint8_t small_refills[SMALL_CLASSES] attribute_tls_model_ie;\n'
             'static __thread unsigned int small_donor[SMALL_CLASSES] attribute_tls_model_ie;'),
            (donor_old, donor_new)]),
    ]
    loads = [('burst', 1), ('burst', 4), ('mix', 4), ('tiny', 1),
             ('peak', 4), ('cross', 4)]
    runner = Path('bench/programs/calls.py').read_text()
    runner, changed = re.subn(r'(?ms)^loads = \[.*?\]\n', f'loads = {loads!r}\n', runner)
    if changed != 1:
        sys.exit('cannot replace calls loads')
    script = work / 'calls.py'
    script.write_text(runner)
    binary = './bin'

if kind == 'apps':
    # Test the promising ARM prefetch against programs with other access
    # patterns before considering an architecture-specific implementation.
    arms = [a for a in arms if a.split('=', 1)[0] in ('current', 'same', 'wide')]

with (out / 'libraries').open('w') as f:
    for arm in arms:
        name, lib = arm.split('=', 1)
        f.write(f'{name},{hashlib.sha256(Path(lib).read_bytes()).hexdigest()}\n')
with (out / 'output').open('w') as o, (out / 'errors').open('w') as e:
    if kind == 'apps':
        command = [sys.executable, 'bench/programs/run.py',
                   'mimalloc-bench/bench', 'bin', str(rounds), str(seed), '4', *arms]
        env = os.environ | {'TESTS': 'larsonN,alloc-test1,alloc-testN,mstressN,rptestN'}
    else:
        command = [sys.executable, str(script), binary, str(rounds), str(seed), *arms]
        env = os.environ
    subprocess.run(command, check=True, stdout=o, stderr=e, env=env)
