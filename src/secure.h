/* Factory: looking for vulnerabilities in programs.
 *
 * FACTORY_SECURITY chooses the scan. `default`, or nothing, looks at the code
 * alone. `advanced` also asks cve.org which published vulnerabilities apply to
 * the software that the program uses.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_SECURE_H
#define FACTORY_SECURE_H

#include "ast.h"

typedef enum { SECURITY_DEFAULT, SECURITY_ADVANCED, SECURITY_UNKNOWN } SecurityMode;
SecurityMode security_mode(void);

/* The default scan, which is part of checking. Adds warnings to the program. */
void check_security(Program *p);

/* The advanced scan. Adds warnings, and writes what was looked up as a JSON
 * object. `native` tells that the program is about to be compiled. */
void check_cves(Program *p, bool native, Buf *json);

/* The names of programs that take code as an argument, such as sh. */
bool is_interpreter(const char *program);

#endif
