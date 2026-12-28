# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Check a complete run of make check on the GitHub base-test machines."""
import re
import sys
from pathlib import Path


# These tests assume adjacent allocations in the old heap.  Until they
# have been ported, allow just the failed layout checks we observed.
guard = '(uintptr_t) guard == base + bytes + 16'
trigger = '(uintptr_t) trigger == expected'
known = {
    'tst-trim-join': guard,
    'tst-trim-segments': guard,
    'tst-trim-overhead': trigger,
    'tst-trim-overhead-mlock': trigger,
    'tst-trim-resume': trigger,
    'tst-trim-walk': ('(uintptr_t) address_of (block[BLOCKS - 1]) == '
                      'base + (BLOCKS - 1) * stride'),
}


def check(lines, status):
    # Every test source plus the extra C++ builds in the Makefile.
    names = {p.stem for ext in ('c', 'cc')
             for p in Path('tests').glob(f'tst-*.{ext}')}
    names.update(['tst-cxx-replaced-aligned', 'tst-cxx-replaced-arrays',
                  'tst-cxx-nopie'])
    pending = {(name, mode) for name in names for mode in ('off', 'on', 'default')}
    passed = failed = 0
    summary = None
    for i, line in enumerate(lines):
        if re.match(r'^\d+ passed,', line):
            if summary is not None:
                raise ValueError('duplicate summary')
            summary = line
        if not line.startswith(('PASS:', 'FAIL:', 'UNSUPPORTED:')):
            continue
        match = re.fullmatch(r'(PASS|FAIL): (\S+) \((\w+)\)(.*)', line)
        if not match or summary is not None:
            raise ValueError(line)
        result, name, mode, tail = match.groups()
        if (name, mode) not in pending:
            raise ValueError(f'duplicate or unknown result: {line}')
        pending.remove((name, mode))
        if result == 'PASS' and not tail:
            passed += 1
        elif (result == 'FAIL' and tail == ' (status 1)' and name in known
              and i + 1 < len(lines)
              and re.fullmatch(rf'tests/{re.escape(name)}\.c:\d+: check failed: '
                               + re.escape(known[name]), lines[i + 1])):
            failed += 1
        else:
            raise ValueError(f'unexpected result: {line}')
    if pending:
        raise ValueError(f'missing results: {sorted(pending)}')
    if summary != f'{passed} passed, {failed} failed, 0 unsupported':
        raise ValueError(f'inconsistent summary: {summary}')
    if status != (2 if failed else 0):
        raise ValueError(f'unexpected make status: {status}')
    print(f'Checked {passed + failed} results, including {failed} known failures')


if __name__ == '__main__':
    check(Path(sys.argv[1]).read_text().splitlines(), int(sys.argv[2]))
