/* Factory: use files that others share.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_ADD_H
#define FACTORY_ADD_H

#include "ast.h"

/* Fetch a file and all that it imports into packages/NAME, and tell what they
 * may do. Without `write`, only tell. */
int cmd_add(const char *url, const char *name, bool write, Buf *out);

#endif
