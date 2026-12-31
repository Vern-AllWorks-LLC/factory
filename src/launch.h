/* Factory: options, and running a checked program.
 * Shared by the command line and by programs made with `factory build`.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_LAUNCH_H
#define FACTORY_LAUNCH_H

#include "host.h"

/* Exit statuses, apart from those a program returns itself. */
enum { EXIT_OK = 0, EXIT_PROBLEMS = 1, EXIT_USAGE = 2, EXIT_FAULT = 3 };

/* Options shared by the commands; each command rejects those it does not use. */
typedef struct {
    bool json, strict, write, check, allow_changed, delete, tests, emit_c;
    bool quiet; /* a compiled program: its findings were reported when it was built */
    bool folder; /* one of several files */
    const char *batch;
    const char *node, *with, *before, *after, *expect_hash, *record;
    const char *allow_read, *allow_write, *cache, *output;
    int cases;
    uint64_t seed;
    bool has_seed;
    uint64_t max_steps, max_mb, max_time;
    Host host;
    char *pos[8];
    int npos;
    char **rest;
    int nrest;
} Options;

int fail_usage(const char *fmt, const char *arg);
/* `allowed` is a space-separated list of option names, with a space at both ends. */
int parse_options(Options *o, int argc, char **argv, const char *allowed);
/* Options of `factory run`, which `factory build` fixes in a program. */
#define RUN_OPTIONS                                                                                  \
    " json allow-read allow-write allow-env allow-run allow-net allow-clock allow-random max-steps " \
    "max-memory max-time record seed "

/* Print and free. */
void emit(Buf *b);
/* Check before running; on errors, report them and return false. */
bool ready(Options *o, Program *p);
Decl *find_main(Program *p);
int cmd_run(Options *o, Program *p);
int cmd_replay(Options *o, Program *p);

/* Programs may recurse deeply, so everything runs on a thread with a large stack. */
int on_big_stack(int (*fn)(int argc, char **argv), int argc, char **argv);

#endif
