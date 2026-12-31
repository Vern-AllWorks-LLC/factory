/* Factory: functions that a host program provides.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_FOREIGN_H
#define FACTORY_FOREIGN_H

#include "interp.h"

/* Call `foreign fn d`. Borrows the arguments; the result is d's Result. */
Value call_foreign(Interp *in, Decl *d, Value *args);

#endif
