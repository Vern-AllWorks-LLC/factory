/* Factory: static proof of contracts.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_PROVE_H
#define FACTORY_PROVE_H

#include "cache.h"

/* Try to prove that no function or test of the root module can break a
 * contract or fault. If `only` is set, look at that declaration alone. */
int run_proofs(Program *p, const char *only, Cache *cache, bool json, Buf *out);

#endif
