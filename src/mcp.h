/* Factory: a Model Context Protocol server.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_MCP_H
#define FACTORY_MCP_H

/* Serve requests on standard input until it ends. Files are limited to the
 * current folder. `run_args` are options passed to every `run`, which is where
 * the person who starts the server decides what programs may do. */
int serve_mcp(int (*command)(int argc, char **argv), char **run_args, int nrun_args);

#endif
