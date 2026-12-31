# Factory. Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
CC ?= cc
CFLAGS ?= -O2 -g
PREFIX ?= /usr/local
STRIP ?= strip

override CFLAGS += -std=c11 -D_XOPEN_SOURCE=700 -Wall -Wextra -Wpedantic -Wshadow

# The usual defences for a program that reads what others wrote. The sanitizer
# builds have better ones of their own.
HARDEN ?= -fstack-protector-strong $(if $(filter -O1 -O2 -O3 -Os,$(CFLAGS)),-U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=2)

# Windows needs MinGW-w64 with the UCRT, as in MSYS2.
ifeq ($(OS),Windows_NT)
EXE := .exe
SO ?= dll
PIC ?=
LDLIBS += -static -lm -lpthread -lbcrypt -lwinhttp
MANIFEST := build/manifest.o
EMBED += -DMANIFEST_FILE='"build/manifest.o"'
else
LDLIBS += -lm -lpthread -ldl
ifeq ($(shell uname -s),Darwin)
SO ?= dylib
else
HARDEN_LD ?= -Wl,-z,relro,-z,now,-z,noexecstack
PIE ?= -pie
endif
endif

SRC := $(filter-out src/embed.c,$(wildcard src/*.c))
OBJ := $(SRC:src/%.c=build/%.o)
HDR := $(wildcard src/*.h)

# What programs made with `factory build` are linked with.
RUNTIME := $(filter-out build/main.o build/build.o build/lsp.o build/mcp.o build/prove.o build/verify.o build/cve.o build/add.o,$(OBJ))
NATIVE_HDR := $(addprefix src/,util.h os.h ast.h builtins.h interp.h host.h parallel.h native.h)
EMBED += -DRUNTIME_FILE='"build/runtime.a"' -DHEADERS_FILE='"build/headers.h"'

all: build/factory$(EXE)

build/factory$(EXE): $(OBJ) build/embed.o $(MANIFEST)
	$(CC) $(CFLAGS) $(HARDEN) $(PIE) $(HARDEN_LD) $(LDFLAGS) -o $@ $(OBJ) build/embed.o $(MANIFEST) $(LDLIBS)

build/manifest.o: src/factory.rc src/factory.manifest | build
	windres -I src -o $@ src/factory.rc

build/%.o: src/%.c $(HDR) | build
	$(CC) $(CFLAGS) $(HARDEN) $(PIC) -c -o $@ $<

build/embed.o: src/embed.c build/runtime.a build/headers.h $(MANIFEST)
	$(CC) $(CFLAGS) $(PIC) $(EMBED) -c -o $@ src/embed.c

build/runtime.a: $(RUNTIME)
	rm -f $@
	$(AR) rcs $@ $(RUNTIME)
	$(STRIP) -S $@ 2> /dev/null || true

# The library for host programs: see src/factory.h.
PIC ?= -fPIC -fvisibility=hidden
LIB := $(filter-out build/main.o build/build.o build/lsp.o build/mcp.o build/launch.o build/native.o build/cve.o build/bridge.o build/add.o,$(OBJ))
SO ?= so

lib: build/libfactory.a build/libfactory.$(SO)

build/libfactory.a: $(LIB)
	rm -f $@
	$(AR) rcs $@ $(LIB)

build/libfactory.$(SO): $(LIB)
	$(CC) $(CFLAGS) $(HARDEN) -shared $(HARDEN_LD) $(LDFLAGS) -o $@ $(LIB) $(LDLIBS)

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

build/cve_test: tests/cve_test.c $(OBJ)
	$(CC) $(CFLAGS) -o $@ tests/cve_test.c $(RUNTIME) build/prove.o build/verify.o $(LDLIBS)

test: build/factory$(EXE) build/verify_test build/cve_test
	build/verify_test 5000
	rm -rf build/cve && mkdir build/cve && build/cve_test build/cve && rm -rf build/cve
	sh tests/run.sh build/factory$(EXE)

test-san: build/factory-san
	ASAN_OPTIONS=detect_leaks=0 sh tests/run.sh build/factory-san

install: build/factory$(EXE)
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 755 build/factory$(EXE) $(DESTDIR)$(PREFIX)/bin/factory$(EXE)

clean:
	rm -rf build

.PHONY: all test test-san install clean
