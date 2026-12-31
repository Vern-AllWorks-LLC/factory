/* Factory: programs as a service on standard input and output, for languages
 * that would rather start a process than load a library.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_BRIDGE_H
#define FACTORY_BRIDGE_H

/* One call: prints the answer of factory_call. */
int cmd_call(const char *path, const char *function, const char *arguments, const char *options);
/* Many calls, and functions of the host: see bridge.c. */
int cmd_serve(const char *path);

#endif
