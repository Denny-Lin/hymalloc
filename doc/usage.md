# Using hymalloc

[README](../README.md) · [Design and limitations](design.md) · [Testing](testing.md)

## Source

v0.4.0 combines the small-block and heap learners described in
[Design](design.md). Release preparation and archive validation are tracked
in [the release notes](releases/v0.4.0.md). The tested environments are
Linux x86-64 and ARM64.

```sh
make
LD_PRELOAD="$PWD/libhymalloc.so" ./program
```

Preload at process startup, or link the library when building the program.
Continue using `malloc`, `calloc`, `realloc` and `free` normally. Allocations
that the program has not freed remain the program's responsibility.

Use a library path without spaces or colons. Set `HYMALLOC_VERBOSE=1` to
print the loaded version and release budget. Running `./libhymalloc.so`
prints the library's version and authorship information.

`make install` installs in `/usr/local/lib` by default and creates the
versioned library symlinks. A program can link with `-lhymalloc` after
installation; ensure its linker and runtime loader can find that directory.

## Release binaries

The following commands target the
[v0.4.0 archives](https://github.com/Denny-Lin/hymalloc/releases/tag/v0.4.0),
available after publication. For ARM64, replace `x64` with `arm64` in both
commands. Native builds and tests of the exact archives are pending.

```sh
tar xzf hymalloc-v0.4.0-linux-x64.tar.gz
LD_PRELOAD="$PWD/hymalloc-v0.4.0-linux-x64/lib/libhymalloc.so" ./program
```

The packaging target is glibc 2.34 or later. Compatibility is checked from
the built library's required symbols and by running the packaged files on
Ubuntu 22.04, Ubuntu 24.04 and Debian 12 on each architecture. See
[Testing](testing.md) for completed results.

## Ubuntu PPA

Install from the [PPA](https://launchpad.net/~denny0707/+archive/ubuntu/hymalloc),
then check which version is installed. The PPA remains on **v0.3.0** and is
separate from the v0.4.0 GitHub release preparation.

```sh
sudo add-apt-repository ppa:denny0707/hymalloc
sudo apt update
sudo apt install libhymalloc0
dpkg-query -W libhymalloc0
LD_PRELOAD=/usr/lib/$(uname -m)-linux-gnu/libhymalloc.so.0 ./program
```

## Release budget

`glibc.malloc.trim_overhead` selects a maintenance-work target in tenths
of a percent:

| Value | Target |
| ---: | --- |
| `10` | 1%, default |
| `50` | 5% |
| `0` | Adaptive page release disabled |

```sh
GLIBC_TUNABLES=glibc.malloc.trim_overhead=50 LD_PRELOAD="$PWD/libhymalloc.so" ./program
```

This target does not bound total application slowdown, CPU use or the
longest call. Bookkeeping and page faults also affect performance. Setting
zero leaves small-cache maintenance, ordinary unmapping and explicit
`malloc_trim` available. The workload determines how much can be returned.

The compatibility layer also parses the glibc malloc tunables `top_pad`,
`perturb`, `mmap_threshold`, `trim_threshold`, `mmap_max`, `arena_max`,
`arena_test`, `tcache_max`, `tcache_count` and `hugetlb`, and environment
aliases for the first seven. These settings do not reproduce the old
cache-capacity semantics on the new small-block path; `tcache_count=0`
disables that path. `MALLOC_CHECK_` and `glibc.malloc.check` are unsupported.
