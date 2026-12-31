/* Factory: tests, generated inputs and counterexamples.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_TESTGEN_H
#define FACTORY_TESTGEN_H

#include "cache.h"

/* Run every test of the root module, and search for inputs that break the
 * contract of every pure function with an `ensures`. */
int run_tests(Program *p, int cases, uint64_t seed, Cache *cache, bool json, Buf *out);

#endif
