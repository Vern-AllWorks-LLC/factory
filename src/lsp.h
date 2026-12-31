/* Factory: a language server.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_LSP_H
#define FACTORY_LSP_H

/* Serve an editor over standard input and output until it says to exit. */
int serve_lsp(void);
/* One request, run by the server in a process of its own. */
int lsp_worker(void);

#endif
