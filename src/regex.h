/* Factory: regular expressions whose time grows with the length of the text
 * and of the pattern, and never faster.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_REGEX_H
#define FACTORY_REGEX_H

#include "util.h"

#define REGEX_GROUPS 16 /* with the whole match */

typedef struct Regex Regex;

/* Returns NULL, with a message and the place in the pattern, if it is malformed.
 * The caller frees the result. */
Regex *regex_new(const char *pattern, size_t n, const char **error, int *at);
void regex_free(Regex *r);
int regex_groups(const Regex *r);

/* The first match at or after `from`, as byte offsets: at[2 * g] and at[2 * g + 1]
 * for group g, or -1. `work` is called now and then with the steps taken, and
 * may not return. */
bool regex_find(Regex *r, const char *s, size_t n, size_t from, int64_t at[2 * REGEX_GROUPS], void (*work)(void *ctx, uint64_t steps), void *ctx);

#endif
