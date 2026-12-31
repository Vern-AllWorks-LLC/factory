/* Factory: capabilities, effects, and the effect journal.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_HOST_H
#define FACTORY_HOST_H

#include <stdio.h>

#include "interp.h"

struct Host {
    bool granted[CAP_COUNT];
    int read_fd, write_fd; /* granted folders, or -1 */
    VEC(const char *) env_names;
    VEC(const char *) programs;
    bool seeded;
    uint64_t seed;

    bool capture; /* collect console output instead of printing it */
    Buf out, err;

    FILE *journal; /* recording */
    bool replaying;
    Buf recorded;  /* the journal being replayed */
    size_t pos;
    uint64_t seq;
};

void host_init(Host *h);
void host_free(Host *h);

/* Perform, record or replay one effect. Borrows the arguments. */
Value host_effect(Interp *in, Expr *e, Value *args);

/* Next line of the journal being replayed, or false at the end. */
bool journal_line(Host *h, const char **line, size_t *n);

/* splitmix64 step. */
uint64_t next_random(uint64_t *state);

#endif
