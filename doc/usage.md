# Usage and configuration

[README](../README.md) · [Design and limits](design.md)


The [release archives](https://github.com/Denny-Lin/hymalloc/releases)
require Linux with glibc 2.34 or later. For ARM64, replace `x64` with
`arm64` in both commands.

```sh
tar xzf hymalloc-v0.3.0-linux-x64.tar.gz
LD_PRELOAD="$PWD/hymalloc-v0.3.0-linux-x64/lib/libhymalloc.so" ./program
```

Keep calling `free` as usual. Use a library path without spaces or
colons. Add `HYMALLOC_VERBOSE=1` before the command to check the
loaded version and budget.

### Ubuntu packages

Install from the [PPA](https://launchpad.net/~denny0707/+archive/ubuntu/hymalloc)
and check the installed version with `dpkg-query`.

```sh
sudo add-apt-repository ppa:denny0707/hymalloc
sudo apt update
sudo apt install libhymalloc0
dpkg-query -W libhymalloc0
LD_PRELOAD=/usr/lib/$(uname -m)-linux-gnu/libhymalloc.so.0 ./program
```

### From source

In a [source checkout](https://github.com/Denny-Lin/hymalloc), run

```sh
make
make check
LD_PRELOAD="$PWD/libhymalloc.so" ./program
```

Running `./libhymalloc.so` prints the version. `make install` installs
the library in `/usr/local/lib` by default. You can also link a program
with `-lhymalloc`.

## Configuration

Each arena targets 1% of elapsed time for scanning, returning pages and
the estimated cost of faulting them back in. The delay adapts to the
workload. You choose the budget with `glibc.malloc.trim_overhead` in
tenths of a percent. The default is `10`. Use `50` for 5% or `0` to
disable adaptive release of idle pages.

```sh
GLIBC_TUNABLES=glibc.malloc.trim_overhead=50 LD_PRELOAD="$PWD/lib/libhymalloc.so" ./program
```

Run this example from the extracted release directory. hymalloc also
accepts the glibc malloc tunables `top_pad`, `perturb`, `mmap_threshold`,
`trim_threshold`, `mmap_max`, `arena_max`, `arena_test`, `tcache_max`,
`tcache_count` and `hugetlb`, plus the environment aliases for the first
seven. `MALLOC_CHECK_` and `glibc.malloc.check` are unsupported.

