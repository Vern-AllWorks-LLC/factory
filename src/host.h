/* Factory: capabilities, effects, and the effect journal.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_HOST_H
#define FACTORY_HOST_H

#include <pthread.h>
#include <stdio.h>

#include "interp.h"

typedef struct {
    const char *text, *task;
    size_t len, task_len;
} JournalLine;

struct Host {
    bool granted[CAP_COUNT];
    int read_fd, write_fd; /* granted folders, or -1 */
    VEC(const char *) env_names;
    VEC(const char *) programs;
    VEC(const char *) hosts; /* name, or name:port */
    bool seeded;
    uint64_t seed;

    bool capture; /* collect console output instead of printing it */
    Buf out, err;

    FILE *journal; /* recording */
    pthread_mutex_t lock; /* guards the journal and standard input */
    bool replaying;
    Buf recorded;         /* the journal being replayed */
    VEC(JournalLine) lines;
    atomic_ullong effects;
};

void host_init(Host *h);
void host_free(Host *h);

/* Perform, record or replay one effect. Borrows the arguments. */
Value host_effect(Interp *in, Expr *e, Value *args);

/* Split the recorded text into lines. */
void index_journal(Host *h);

/* Move the console output of a finished task to the one that started it. */
void pass_output(Interp *to, Interp *from);

/* splitmix64 step. */
uint64_t next_random(uint64_t *state);

#endif
