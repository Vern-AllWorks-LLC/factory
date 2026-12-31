/* Factory: compiling to native programs.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_BUILD_H
#define FACTORY_BUILD_H

#include "ast.h"

/* Compile a checked program with the C compiler of the system ($CC, or cc).
 * With `tests`, the result runs the tests instead of main. With `emit_c`, the
 * output is the C source. The other options are fixed in the program. */
int cmd_build(Program *p, const char *output, bool tests, bool emit_c, int argc, char **argv);

#endif
