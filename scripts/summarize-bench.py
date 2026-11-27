#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Summarize the output of bench.sh: for each configuration, print the
# median of each column over the runs, with the smallest and largest
# value in brackets.
#
# Usage: summarize-bench.py FILE

import csv
import statistics
import sys

COLUMNS = [
    ("total_s", "Total s", "{:.2f}"),
    ("steady_ops_per_s", "Ops/s, steady", "{:.0f}"),
    ("steady_rss_mb", "RSS mean, steady", "{:.0f}"),
    ("end_rss_mb", "RSS at end", "{:.0f}"),
    ("minflt", "Page faults", "{:.0f}"),
]


def main():
    runs = {}
    with open(sys.argv[1], newline="") as f:
        for row in csv.DictReader(f):
            runs.setdefault(row["label"], []).append(row)

    header = ["Run", "Rounds"] + [title for _, title, _ in COLUMNS]
    print("| " + " | ".join(header) + " |")
    print("| --- | ---: |" + " ---: |" * len(COLUMNS))
    for label, rows in runs.items():
        cells = [label, str(len(rows))]
        for key, _, fmt in COLUMNS:
            values = [float(row[key]) for row in rows]
            cells.append("{} ({}–{})".format(
                fmt.format(statistics.median(values)),
                fmt.format(min(values)), fmt.format(max(values))))
        print("| " + " | ".join(cells) + " |")


main()
