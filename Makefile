# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# make            build libhymalloc.so
# make check      run the tests against it
# make install    install it in $(PREFIX)/lib
# make clean

CC ?= gcc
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
# protector and no fortified string functions.
HYMALLOC_CFLAGS = -fPIC -std=gnu11 -fgnu89-inline -fvisibility=hidden \
	-fno-semantic-interposition -ftls-model=initial-exec \
	-fno-stack-protector -U_FORTIFY_SOURCE \
	-DUSE_TCACHE=1 -DMORECORE_CLEARS=2 \
	-include src/compat/prelude.h -Isrc/compat -Isrc/glibc \
	-Isrc/glibc/malloc -Isrc/glibc/include \
	-Isrc/glibc/sysdeps/unix/sysv/linux -Isrc/glibc/sysdeps/nptl \
	-Isrc/glibc/sysdeps/generic
ifneq ($(INTERP),)
HYMALLOC_CFLAGS += -DHYMALLOC_INTERP='"$(INTERP)"'
endif

SOURCES = src/hymalloc.c src/version.h \
	$(wildcard src/compat/*.h src/compat/elf/*.h) \
	$(shell find src/glibc -type f)

TESTS = $(patsubst tests/%.c,build/%,$(wildcard tests/tst-*.c))

all: libhymalloc.so

libhymalloc.so: Makefile $(SOURCES)
	$(CC) $(CFLAGS) $(HYMALLOC_CFLAGS) -pthread -shared -Wl,-z,defs \
		-Wl,-soname,$(SONAME) -Wl,-e,hymalloc_main -Wl,-z,initfirst \
		-o $@ \
		src/hymalloc.c $(LDFLAGS)

# -fno-builtin keeps the compiler from removing calls of malloc and free
# whose result the test does not use.
build/%: tests/%.c tests/test.h
	@mkdir -p build
	$(CC) -O2 -g -Wall -fno-builtin -pthread -o $@ $< $(LDFLAGS)

# Interpose the clock and madvise only in this test executable.
build/tst-trim-segments: override LDFLAGS += -Wl,--export-dynamic

# tst-fork-order needs a second library.
build/libfork-order.so: tests/lib-fork-order.c
	@mkdir -p build
	$(CC) -O2 -g -Wall -fno-builtin -fPIC -shared -o $@ $<

build/tst-fork-order: tests/tst-fork-order.c tests/test.h build/libfork-order.so
	$(CC) -O2 -g -Wall -fno-builtin -pthread -o $@ $< \
		-Lbuild -lfork-order -Wl,-rpath,'$$ORIGIN' $(LDFLAGS)

check: libhymalloc.so $(TESTS)
	@sh tests/run.sh $(abspath libhymalloc.so) $(TESTS)

install: libhymalloc.so
	install -D -m 755 libhymalloc.so $(DESTDIR)$(LIBDIR)/libhymalloc.so.$(VERSION)
	ln -sf libhymalloc.so.$(VERSION) $(DESTDIR)$(LIBDIR)/$(SONAME)
	ln -sf $(SONAME) $(DESTDIR)$(LIBDIR)/libhymalloc.so

clean:
	rm -rf libhymalloc.so build

.PHONY: all check install clean
