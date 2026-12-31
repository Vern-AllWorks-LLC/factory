/* Factory: structured parallel tasks.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_PARALLEL_H
#define FACTORY_PARALLEL_H

#include "interp.h"

/* Run calls[i] with the arguments args[first[i]...] for each i, and return a
 * list object of the results. When every[] would repeat one call, pass
 * single = true and only calls[0] is read. Raises the fault of the first task,
 * by position, that failed. */
Value run_tasks(Interp *in, Expr **calls, bool single, Value *args, const int *first, int64_t n);

#endif
