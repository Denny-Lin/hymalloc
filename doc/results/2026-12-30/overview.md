# hymalloc and fixed competitors

Twelve paired random/reverse rounds on five VMs per architecture.
Calls throughput and tails below are the four-thread burst workload.
malloc latency includes payload writes and clock measurement overhead.
Quantiles are medians of per-run quantiles, not a pooled-call quantile.
RSS is observed process peak over eleven fixed-work programs.
It is not idle retention or heap-only memory.

Candidate: hymalloc 0.3.1-dev, source tree `9262a9773761689e1f516fc783a7a18c4f9532f4`.
Competitor binaries reused from run 52276457365. All timings below are new measurements on the same VMs.

## x86_64

| Profile | Allocations/s | malloc+write p99 us | p99.9 us | Peak RSS index vs glibc [95% CI] |
| --- | ---: | ---: | ---: | ---: |
| glibc | 32633327.041 | 0.090 | 0.155 | 1.000 [1.000, 1.000] |
| glibc-same | 32636930.564 | 0.090 | 0.150 | 1.000 [0.999, 1.001] |
| glibc-trim | 32500762.009 | 0.090 | 0.160 | 1.000 [0.996, 1.004] |
| google | 30934177.935 | 0.140 | 0.288 | 1.574 [1.566, 1.583] |
| google-bg | 30864926.629 | 0.140 | 0.280 | 1.576 [1.566, 1.585] |
| jemalloc | 30654534.050 | 0.424 | 0.632 | 1.164 [1.160, 1.168] |
| mimalloc | 36685525.322 | 0.090 | 0.508 | 1.616 [1.607, 1.626] |
| hymalloc-1 | 37043088.840 | 0.060 | 0.116 | 1.031 [1.027, 1.035] |
| hymalloc-5 | 36836419.087 | 0.060 | 0.120 | 1.029 [1.025, 1.032] |

Full per-workload results, counts, paired ratios and intervals are in report.json.

Direct hymalloc/reference ratios with 95% intervals follow.
Higher throughput is better. Lower tails, CPU and RSS are better.
An interval crossing 1 does not establish a difference in this experiment.

| hymalloc | Reference | Burst4 throughput | p99 | p99.9 | Fixed11 CPU | Peak RSS |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| hymalloc-1 | glibc | 1.114 [1.084, 1.145] | 0.706 [0.639, 0.780] | 0.715 [0.603, 0.848] | 0.922 [0.913, 0.931] | 1.031 [1.027, 1.035] |
| hymalloc-1 | glibc-trim | 1.115 [1.085, 1.146] | 0.696 [0.647, 0.748] | 0.699 [0.595, 0.820] | 0.918 [0.909, 0.928] | 1.031 [1.025, 1.037] |
| hymalloc-1 | google | 1.189 [1.177, 1.200] | 0.460 [0.436, 0.486] | 0.431 [0.325, 0.572] | 0.944 [0.938, 0.950] | 0.655 [0.649, 0.661] |
| hymalloc-1 | google-bg | 1.191 [1.182, 1.199] | 0.456 [0.436, 0.478] | 0.430 [0.325, 0.569] | 0.943 [0.936, 0.950] | 0.654 [0.649, 0.658] |
| hymalloc-1 | jemalloc | 1.199 [1.179, 1.219] | 0.146 [0.139, 0.154] | 0.174 [0.140, 0.216] | 0.751 [0.735, 0.767] | 0.886 [0.880, 0.892] |
| hymalloc-1 | mimalloc | 0.991 [0.959, 1.024] | 0.695 [0.657, 0.734] | 0.207 [0.176, 0.243] | 1.055 [1.048, 1.063] | 0.638 [0.632, 0.644] |
| hymalloc-5 | glibc | 1.111 [1.082, 1.140] | 0.705 [0.639, 0.778] | 0.723 [0.613, 0.853] | 0.924 [0.916, 0.932] | 1.029 [1.025, 1.032] |
| hymalloc-5 | glibc-trim | 1.113 [1.084, 1.143] | 0.696 [0.647, 0.748] | 0.711 [0.603, 0.838] | 0.918 [0.909, 0.927] | 1.029 [1.024, 1.035] |
| hymalloc-5 | google | 1.188 [1.177, 1.199] | 0.460 [0.436, 0.486] | 0.434 [0.333, 0.564] | 0.944 [0.937, 0.952] | 0.654 [0.650, 0.659] |
| hymalloc-5 | google-bg | 1.192 [1.186, 1.197] | 0.456 [0.436, 0.478] | 0.433 [0.334, 0.562] | 0.943 [0.935, 0.951] | 0.653 [0.648, 0.659] |
| hymalloc-5 | jemalloc | 1.195 [1.175, 1.215] | 0.147 [0.139, 0.154] | 0.175 [0.140, 0.218] | 0.751 [0.735, 0.767] | 0.884 [0.878, 0.890] |
| hymalloc-5 | mimalloc | 0.988 [0.958, 1.019] | 0.695 [0.657, 0.734] | 0.210 [0.177, 0.249] | 1.056 [1.048, 1.065] | 0.637 [0.631, 0.643] |

## aarch64

| Profile | Allocations/s | malloc+write p99 us | p99.9 us | Peak RSS index vs glibc [95% CI] |
| --- | ---: | ---: | ---: | ---: |
| glibc | 23951353.253 | 0.104 | 0.232 | 1.000 [1.000, 1.000] |
| glibc-same | 23992508.294 | 0.104 | 0.232 | 0.993 [0.977, 1.010] |
| glibc-trim | 23894004.602 | 0.104 | 0.232 | 0.989 [0.982, 0.995] |
| google | 14556734.662 | 0.424 | 0.852 | 1.358 [1.313, 1.405] |
| google-bg | 14605636.626 | 0.420 | 0.852 | 1.364 [1.319, 1.411] |
| jemalloc | 24292569.935 | 0.104 | 0.876 | 0.938 [0.906, 0.972] |
| mimalloc | 23066887.328 | 0.224 | 1.768 | 1.389 [1.346, 1.434] |
| hymalloc-1 | 23468584.041 | 0.168 | 0.280 | 0.800 [0.772, 0.829] |
| hymalloc-5 | 23482976.706 | 0.168 | 0.280 | 0.800 [0.771, 0.829] |

Full per-workload results, counts, paired ratios and intervals are in report.json.

Direct hymalloc/reference ratios with 95% intervals follow.
Higher throughput is better. Lower tails, CPU and RSS are better.
An interval crossing 1 does not establish a difference in this experiment.

| hymalloc | Reference | Burst4 throughput | p99 | p99.9 | Fixed11 CPU | Peak RSS |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| hymalloc-1 | glibc | 0.980 [0.974, 0.986] | 1.630 [1.589, 1.673] | 1.225 [1.131, 1.326] | 0.984 [0.981, 0.988] | 0.800 [0.772, 0.829] |
| hymalloc-1 | glibc-trim | 0.983 [0.977, 0.988] | 1.623 [1.602, 1.644] | 1.235 [1.179, 1.293] | 0.979 [0.975, 0.982] | 0.809 [0.799, 0.818] |
| hymalloc-1 | google | 1.607 [1.584, 1.631] | 0.403 [0.389, 0.417] | 0.328 [0.314, 0.342] | 0.918 [0.913, 0.922] | 0.589 [0.587, 0.591] |
| hymalloc-1 | google-bg | 1.605 [1.586, 1.625] | 0.407 [0.391, 0.424] | 0.327 [0.312, 0.343] | 0.916 [0.911, 0.921] | 0.585 [0.584, 0.587] |
| hymalloc-1 | jemalloc | 0.966 [0.961, 0.971] | 1.630 [1.605, 1.656] | 0.317 [0.302, 0.332] | 0.757 [0.753, 0.762] | 0.853 [0.852, 0.854] |
| hymalloc-1 | mimalloc | 1.018 [1.014, 1.022] | 0.751 [0.727, 0.776] | 0.160 [0.153, 0.167] | 1.072 [1.069, 1.075] | 0.577 [0.572, 0.582] |
| hymalloc-5 | glibc | 0.981 [0.974, 0.987] | 1.615 [1.582, 1.649] | 1.223 [1.135, 1.317] | 0.986 [0.984, 0.988] | 0.800 [0.771, 0.829] |
| hymalloc-5 | glibc-trim | 0.982 [0.976, 0.989] | 1.608 [1.586, 1.629] | 1.231 [1.149, 1.319] | 0.980 [0.977, 0.983] | 0.809 [0.798, 0.819] |
| hymalloc-5 | google | 1.609 [1.589, 1.629] | 0.399 [0.386, 0.412] | 0.328 [0.312, 0.344] | 0.919 [0.915, 0.923] | 0.589 [0.587, 0.590] |
| hymalloc-5 | google-bg | 1.608 [1.590, 1.626] | 0.402 [0.388, 0.415] | 0.324 [0.311, 0.338] | 0.917 [0.914, 0.920] | 0.585 [0.584, 0.587] |
| hymalloc-5 | jemalloc | 0.966 [0.962, 0.970] | 1.623 [1.602, 1.644] | 0.315 [0.297, 0.335] | 0.758 [0.754, 0.761] | 0.853 [0.852, 0.855] |
| hymalloc-5 | mimalloc | 1.018 [1.015, 1.022] | 0.749 [0.726, 0.773] | 0.158 [0.151, 0.166] | 1.074 [1.070, 1.077] | 0.577 [0.572, 0.582] |
