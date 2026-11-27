# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Summarize the output of learning.sh per run and phase: the number of
# cycles, the means of the resident set size before reuse, of the share
# of the freed pages that stayed resident during the wait, of the time
# to allocate the blocks again and of the time spent in free, and the
# release time of the first and the last cycle.

BEGIN { FS = "," }
$1 == "label" { next }
{
  key = $1 "," $2
  if (!(key in n)) order[++keys] = key
  n[key]++
  rss[key] += $5
  realloc[key] += $8
  resident[key] += $9
  freetime[key] += $10
  if (n[key] == 1) first[key] = $7
  last[key] = $7
}
END {
  print "run,phase,cycles,rss_mb,resident_pct,release_ms_first," \
        "release_ms_last,realloc_ms,free_ms"
  for (k = 1; k <= keys; k++)
    {
      key = order[k]
      printf "%s,%d,%.1f,%.0f,%s,%s,%.2f,%.2f\n", key, n[key],
             rss[key] / n[key], resident[key] / n[key], first[key],
             last[key], realloc[key] / n[key], freetime[key] / n[key]
    }
}
