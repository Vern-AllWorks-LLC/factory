/* Factory: regular expressions and dates as functions of the standard library.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_PATTERNS_H
#define FACTORY_PATTERNS_H

#include "interp.h"

void patterns_free(Interp *in);

bool pattern_matches(Interp *in, Obj *pattern, Obj *t);
bool pattern_find(Interp *in, Obj *pattern, Obj *t, Value *out);
Value pattern_find_all(Interp *in, Obj *pattern, Obj *t);
Value pattern_replace(Interp *in, Obj *pattern, Obj *t, Obj *with);

Value date_text(Interp *in, int64_t ms);
bool date_of_text(Obj *t, int64_t *ms);
Value date_record(Interp *in, int64_t ms);
bool date_of_record(Obj *o, int64_t *ms);
int64_t date_day(Interp *in, int64_t ms);

#endif
