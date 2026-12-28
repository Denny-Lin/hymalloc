# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# make            build libhymalloc.so
# make check      run the tests against it
# make install    install it in $(PREFIX)/lib
# make clean

CC ?= gcc
CXX ?= g++
CFLAGS ?= -O2 -g
PREFIX ?= /usr/local
LIBDIR ?= $(PREFIX)/lib

VERSION := $(shell sed -n 's/^\#define HYMALLOC_VERSION "\(.*\)"$$/\1/p' src/version.h)
SONAME = libhymalloc.so.$(firstword $(subst ., ,$(VERSION)))

# The program interpreter of /bin/sh, so that running the library as a
# program prints who made it.
INTERP := $(shell readelf -l /bin/sh 2>/dev/null \
	| sed -n 's/.*interpreter: \([^]]*\)\]/\1/p')

# As glibc builds malloc.c: thread-local variables in the initial-exec
# model, calls inside the library not through the PLT, no stack
# protector and no fortified string functions.  Exceptions of C++ go
# through operator new.
HYMALLOC_CFLAGS = -fPIC -std=gnu11 -fgnu89-inline -fvisibility=hidden \
	-fno-semantic-interposition -ftls-model=initial-exec \
	-fno-stack-protector -U_FORTIFY_SOURCE -funwind-tables \
	-DUSE_TCACHE=1 -DMORECORE_CLEARS=2 \
	-include src/compat/prelude.h -Isrc/compat -Isrc/glibc \
	-Isrc/glibc/malloc -Isrc/glibc/include \
	-Isrc/glibc/sysdeps/unix/sysv/linux -Isrc/glibc/sysdeps/nptl \
	-Isrc/glibc/sysdeps/generic
ifneq ($(INTERP),)
HYMALLOC_CFLAGS += -DHYMALLOC_INTERP='"$(INTERP)"'
endif

SOURCES = src/hymalloc.c src/small.c src/cxx.c src/version.h \
	$(wildcard src/compat/*.h src/compat/elf/*.h) \
	$(shell find src/glibc -type f)

TESTS = $(patsubst tests/%.c,build/%,$(filter-out tests/tst-cxx-dlopen.c,$(wildcard tests/tst-*.c)))
ifneq ($(shell command -v $(CXX) 2>/dev/null),)
TESTS += build/tst-cxx build/tst-cxx-replaced build/tst-cxx-replaced-aligned \
	build/tst-cxx-replaced-arrays build/tst-cxx-dlopen \
	build/tst-cxx-next build/tst-cxx-nopie
endif

all: libhymalloc.so

# The library has to see which operators new and delete of C++ a program has
# replaced, so its own must not be bound to it, as the flags of packages do.
# There are 20, and it looks for 8 of them itself.
CXX_SEEN = readelf -rW build/libhymalloc.so | grep ' _Z[nd]' \
	| grep -cvE 'GLOB_DAT|JUMP|SLOT'
CXX_OWN = readelf -W --dyn-syms build/libhymalloc.so | grep -cE ' [0-9]+ _Z[nd]'

libhymalloc.so: Makefile $(SOURCES)
	@mkdir -p build
	$(CC) $(CFLAGS) $(HYMALLOC_CFLAGS) -pthread -shared -Wl,-z,defs,-z,nodelete \
		-Wl,-soname,$(SONAME) -Wl,-e,hymalloc_main -Wl,-z,initfirst \
		-o build/$@ \
		src/hymalloc.c -ldl $(LDFLAGS) -Wl,-Bno-symbolic
	@if ! command -v readelf > /dev/null; then \
		echo "no readelf: operators new and delete not checked" >&2; \
	elif test "$$($(CXX_SEEN))" -lt 8 || test "$$($(CXX_OWN))" -ne 20; then \
		echo "operators new and delete of programs would not work" >&2; exit 1; \
	fi
	mv build/$@ $@

# -fno-builtin keeps the compiler from removing calls of malloc and free
# whose result the test does not use.
build/%: tests/%.c tests/test.h
	@mkdir -p build
	$(CC) -O2 -g -Wall -fno-builtin -pthread -o $@ $< $(LDFLAGS)

# Interpose the clock, madvise and mmap only in the tests that need them.
build/tst-trim-segments build/tst-trim-join build/tst-trim-walk build/tst-line-release build/tst-small build/tst-small-idle build/tst-small-more build/tst-small-idle-more build/tst-small-learn build/tst-small-limits build/tst-huge-block: override LDFLAGS += -Wl,--export-dynamic

# tst-fork-order needs a second library.
build/libfork-order.so: tests/lib-fork-order.c
	@mkdir -p build
	$(CC) -O2 -g -Wall -fno-builtin -fPIC -shared -o $@ $<

build/tst-fork-order: tests/tst-fork-order.c tests/test.h build/libfork-order.so
	$(CC) -O2 -g -Wall -fno-builtin -pthread -o $@ $< \
		-Lbuild -lfork-order -Wl,-rpath,'$$ORIGIN' $(LDFLAGS)

# The operators of C++.  -w since some calls are wrong on purpose.
CXX_FLAGS = -O2 -g -w -std=c++17 -fsized-deallocation

build/%: tests/%.cc
	@mkdir -p build
	$(CXX) $(CXX_FLAGS) -fno-builtin -pthread -o $@ $< -ldl $(LDFLAGS)

# There the address of a function is one in the program.
build/tst-cxx-nopie: tests/tst-cxx.cc
	@mkdir -p build
	$(CXX) $(CXX_FLAGS) -DNOPIE -fno-builtin -fno-pie -no-pie -o $@ $< -ldl $(LDFLAGS)

build/tst-cxx-replaced-aligned: tests/tst-cxx-replaced.cc
	@mkdir -p build
	$(CXX) $(CXX_FLAGS) -DALIGNED -fno-builtin -o $@ $< $(LDFLAGS)

build/tst-cxx-replaced-arrays: tests/tst-cxx-replaced.cc
	@mkdir -p build
	$(CXX) $(CXX_FLAGS) -DARRAYS -fno-builtin -o $@ $< $(LDFLAGS)

CXX_LIB = $(CXX) $(CXX_FLAGS) -fno-builtin -pthread -fPIC -shared -o $@ $<

build/libcxx-dlopen.so: tests/lib-cxx.cc
	@mkdir -p build
	$(CXX_LIB)

# Not all systems have a static C++ library.
build/libcxx-static.so: tests/lib-cxx.cc
	@mkdir -p build
	$(CXX_LIB) -static-libstdc++ -static-libgcc || $(CXX_LIB)

build/tst-cxx-dlopen: tests/tst-cxx-dlopen.c build/libcxx-dlopen.so \
	build/libcxx-static.so
	$(CC) -O2 -g -Wall -fno-builtin -o $@ $< -Wl,-rpath,'$$ORIGIN' -ldl \
		$(LDFLAGS)

check: libhymalloc.so $(TESTS)
	@sh tests/run.sh $(abspath libhymalloc.so) $(TESTS)

install: libhymalloc.so
	install -D -m 755 libhymalloc.so $(DESTDIR)$(LIBDIR)/libhymalloc.so.$(VERSION)
	ln -sf libhymalloc.so.$(VERSION) $(DESTDIR)$(LIBDIR)/$(SONAME)
	ln -sf $(SONAME) $(DESTDIR)$(LIBDIR)/libhymalloc.so

clean:
	rm -rf libhymalloc.so build

.PHONY: all check install clean
