# Factory. Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
CC ?= cc
CFLAGS ?= -O2 -g
PREFIX ?= /usr/local

override CFLAGS += -std=c11 -D_XOPEN_SOURCE=700 -Wall -Wextra -Wpedantic -Wshadow
LDLIBS += -lm -lpthread -ldl

SRC := $(filter-out src/embed.c,$(wildcard src/*.c))
OBJ := $(SRC:src/%.c=build/%.o)
HDR := $(wildcard src/*.h)

# What programs made with `factory build` are linked with.
RUNTIME := $(filter-out build/main.o build/build.o build/lsp.o build/mcp.o build/prove.o build/verify.o,$(OBJ))
NATIVE_HDR := $(addprefix src/,util.h ast.h builtins.h interp.h host.h parallel.h native.h)
EMBED := -DRUNTIME_FILE='"build/runtime.a"' -DHEADERS_FILE='"build/headers.h"'

all: build/factory

build/factory: $(OBJ) build/embed.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(OBJ) build/embed.o $(LDLIBS)

build/%.o: src/%.c $(HDR) | build
	$(CC) $(CFLAGS) -c -o $@ $<

build/embed.o: src/embed.c build/runtime.a build/headers.h
	$(CC) $(CFLAGS) $(EMBED) -c -o $@ src/embed.c

build/runtime.a: $(RUNTIME)
	rm -f $@
	ar rcs $@ $(RUNTIME)
	strip -S $@

build/headers.h: $(NATIVE_HDR) | build
	grep -hv '^#include "' $(NATIVE_HDR) > $@

# The same program with address and undefined-behaviour checks.
build/factory-san: $(SRC) $(HDR) build/embed.o
	$(CC) $(CFLAGS) -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -o $@ $(SRC) build/embed.o $(LDLIBS)

# And with data race checks.
build/factory-tsan: $(SRC) $(HDR) build/embed.o
	$(CC) $(CFLAGS) -O1 -fsanitize=thread -o $@ $(SRC) build/embed.o $(LDLIBS)

build:
	mkdir -p build

# Attacks on the proof checker.
build/verify_test: tests/verify_test.c $(OBJ)
	$(CC) $(CFLAGS) -o $@ tests/verify_test.c $(RUNTIME) build/verify.o $(LDLIBS)

test: build/factory build/verify_test
	build/verify_test 5000
	sh tests/run.sh build/factory

test-san: build/factory-san
	ASAN_OPTIONS=detect_leaks=0 sh tests/run.sh build/factory-san

install: build/factory
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 755 build/factory $(DESTDIR)$(PREFIX)/bin/factory

clean:
	rm -rf build

.PHONY: all test test-san install clean
