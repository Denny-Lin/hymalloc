# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Summarize the output of learning.sh per run and phase.

BEGIN { FS = "," }
NR == 1 { next }
{
  key = $1 "," $2
  if (!(key in n)) order[++keys] = key
  n[key]++
  rss[key] += $5
  pct[key] += $6
  realloc[key] += $8
  if (n[key] == 1) first[key] = $7
  last[key] = $7
}
END {
  print "run,phase,cycles,rss_mb,released_pct,release_ms_first,release_ms_last,realloc_ms"
  for (k = 1; k <= keys; k++)
    {
      key = order[k]
      printf "%s,%d,%.1f,%.0f,%s,%s,%.2f\n", key, n[key], rss[key] / n[key],
             pct[key] / n[key], first[key], last[key], realloc[key] / n[key]
    }
}
