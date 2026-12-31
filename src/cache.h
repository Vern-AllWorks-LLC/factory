/* Factory: remembering which tests passed and which proofs succeeded.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_CACHE_H
#define FACTORY_CACHE_H

#include "ast.h"

typedef struct Cache Cache;

/* Opens or creates the cache in a folder. NULL on failure, with errno set. */
Cache *cache_open(const char *dir);
void cache_close(Cache *c);

/* The key covers a declaration, everything it depends on, the operation and
 * its settings, so a changed input is a different key. */
void cache_key(Decl *d, const char *operation, char out[65]);
/* Both accept a NULL cache, which holds nothing. */
bool cache_has(Cache *c, const char *key);
void cache_add(Cache *c, const char *key);

#endif
