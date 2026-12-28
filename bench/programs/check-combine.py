# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Reject incomplete or duplicated benchmark results before summarizing."""
import subprocess
import sys
import tempfile
from pathlib import Path

combine = Path(__file__).with_name('combine.py').resolve()
header = 'round,test,arm,time_s'
rows = [f'{r},{test},{arm},1'
        for r in (1, 2) for test in ('one', 'two')
        for arm in ('before', 'new', 'same', 'old')]
cases = {
    'complete': (rows, rows, True),
    'duplicate': (rows + [rows[0]], rows, False),
    'missing reference': (rows[1:], rows, False),
    'missing comparison': ([r for r in rows if r != '1,one,new,1'], rows, False),
    'missing group': ([r for r in rows if not r.startswith('2,one,')], rows, False),
    'missing test on one machine': ([r for r in rows if ',two,' not in r], rows, False),
    'missing round': ([r.replace('2,', '3,', 1) if r.startswith('2,') else r
                       for r in rows], rows, False),
    'nonfinite': ([rows[0].rsplit(',', 1)[0] + ',nan'] + rows[1:], rows, False),
    'zero': ([rows[0].rsplit(',', 1)[0] + ',0'] + rows[1:], rows, False),
}

with tempfile.TemporaryDirectory() as top:
    folders = [Path(top) / str(i) for i in (1, 2)]
    for folder in folders:
        folder.mkdir()
        (folder / 'errors').write_text('clock,1\n')
    for name, (first, second, valid) in cases.items():
        for folder, data in zip(folders, (first, second)):
            (folder / 'output').write_text('\n'.join([header, *data, 'finished 0', '']))
        p = subprocess.run([sys.executable, str(combine), 'before', 'new',
                            *map(str, folders)], capture_output=True, text=True)
        if (p.returncode == 0) != valid:
            sys.exit(f'{name}: unexpected status {p.returncode}\n{p.stdout}{p.stderr}')
        print(f'checked {name}')
