# Factory. Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
CC ?= cc
CFLAGS ?= -O2 -g
PREFIX ?= /usr/local

override CFLAGS += -std=c11 -D_XOPEN_SOURCE=700 -Wall -Wextra -Wpedantic -Wshadow
LDLIBS += -lm -lpthread -ldl

SRC := $(wildcard src/*.c)
OBJ := $(SRC:src/%.c=build/%.o)

all: build/factory

build/factory: $(OBJ)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(OBJ) $(LDLIBS)

build/%.o: src/%.c $(wildcard src/*.h) | build
	$(CC) $(CFLAGS) -c -o $@ $<

# The same program with address and undefined-behaviour checks.
build/factory-san: $(SRC) $(wildcard src/*.h) | build
	$(CC) $(CFLAGS) -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -o $@ $(SRC) $(LDLIBS)

# And with data race checks.
build/factory-tsan: $(SRC) $(wildcard src/*.h) | build
	$(CC) $(CFLAGS) -O1 -fsanitize=thread -o $@ $(SRC) $(LDLIBS)

build:
	mkdir -p build

test: build/factory
	sh tests/run.sh build/factory

test-san: build/factory-san
	ASAN_OPTIONS=detect_leaks=0 sh tests/run.sh build/factory-san

install: build/factory
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 755 build/factory $(DESTDIR)$(PREFIX)/bin/factory

clean:
	rm -rf build

.PHONY: all test test-san install clean
