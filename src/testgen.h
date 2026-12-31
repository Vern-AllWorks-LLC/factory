/* Factory: tests, generated inputs and counterexamples.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_TESTGEN_H
#define FACTORY_TESTGEN_H

#include "cache.h"

/* Run every test of the root module, and search for inputs that break the
 * contract of every pure function with an `ensures`. */
int run_tests(Program *p, int cases, uint64_t seed, Cache *cache, bool json, Buf *out);

/* Run a function or test on a few inputs, and return the arguments that make it
 * fault as JSON, or NULL. Running into a limit does not count. */
const char *refute_by_running(Program *p, Decl *d);

#endif
