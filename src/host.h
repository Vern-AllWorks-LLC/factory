/* Factory: capabilities, effects, and the effect journal.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_HOST_H
#define FACTORY_HOST_H

#include <pthread.h>
#include <stdio.h>

#include "interp.h"
#include "os.h"

typedef struct {
    const char *text, *task;
    size_t len, task_len;
} JournalLine;

struct Host {
    bool granted[CAP_COUNT];
    Folder *read_folder, *write_folder;
    VEC(const char *) env_names;
    VEC(const char *) programs;
    VEC(const char *) hosts; /* name, or name:port */
    bool seeded;
    uint64_t seed;

    bool capture; /* collect console output instead of printing it */
    Buf out, err;
    /* Given instead of standard input, by a host program. */
    bool has_input;
    const char *input;
    size_t input_len;

    FILE *journal; /* recording */
    /* Functions of the host program. Returns whether it succeeded; `out` is the
     * result as JSON, or a message. */
    bool (*ask)(void *ctx, const char *function, const char *arguments, Buf *out);
    void *ask_ctx;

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

/* The events of an HTTP exchange, one at a time. An open stream is closed by
 * stream_close, or by interp_protect if a fault passes the loop. */
Stream *stream_open(Interp *in, Expr *e, Value *args);
bool stream_next(Interp *in, Stream *s, Value *event);
void stream_close(Interp *in, Stream *s);
void stream_abandon(Interp *in);
/* All events at once. Borrows the arguments. */
Value collect_stream(Interp *in, Expr *e, Value *args);

/* Which tasks of a group missed its deadline. Recording returns an error
 * message or NULL. Recalling returns false when this is not a replay. */
const char *record_late(Interp *in, int64_t within, int64_t n, const bool *late);
bool recall_late(Interp *in, int64_t within, int64_t n, bool *late);

/* Split the recorded text into lines. */
void index_journal(Host *h);

/* Move the console output of a finished task to the one that started it. */
void pass_output(Interp *to, Interp *from);

/* splitmix64 step. */
uint64_t next_random(uint64_t *state);

#endif
