/* Factory: structured parallel tasks.
 *
 * Results do not depend on scheduling. Each task has its own heap, step count,
 * random stream, output buffer and journal stream, and shares nothing it could
 * change. Results are taken in order, and when tasks fail, the first by
 * position is reported: tasks before it run to their end, those after it are
 * cancelled. No task outlives the statement that started it.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include "parallel.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"

#define WINDOW 8              /* tasks of one group alive at a time */
#define THREAD_DEPTH 2        /* groups nested deeper run their tasks in turn */
#define TASK_STACK ((size_t)64 << 20)

typedef struct {
    Interp in;
    Cancel cancel;
    Expr *call;
    Value *args; /* owned by the parent, only read here */
    Value result;
    pthread_t thread;
    bool threaded, ok;
} Task;

/* Deep copy into another heap. Reads the source without touching its counts. */
static Value copy_value(Interp *to, Value v) {
    if (v.k != V_OBJ) return v;
    guard_stack(to);
    Obj *o = v.u.o;
    Value r;
    switch (o->kind) {
    case O_TEXT: return new_text(to, o->u.s, (size_t)o->n);
    case O_CAP: return new_cap(to, o->tag, o->u.s);
    case O_AGG:
        r = new_agg(to, o->tag, (int)o->n);
        for (int64_t i = 0; i < o->n; i++) {
            Value c = copy_value(to, o->u.v[i]);
            r.u.o->u.v[i] = c;
        }
        return r;
    case O_LIST:
        r = new_list(to, o->n);
        for (int64_t i = 0; i < o->n; i++) {
            Value c = copy_value(to, o->u.v[i]);
            r.u.o->u.v[i] = c;
        }
        return r;
    default:
        r = new_map(to);
        for (int64_t i = 0; i < o->n; i++) {
            Value k = copy_value(to, o->u.v[2 * i]), x = copy_value(to, o->u.v[2 * i + 1]);
            map_append(to, r.u.o, k, x);
        }
        return r;
    }
}

static void task_body(Interp *in, void *arg) {
    Task *t = arg;
    /* A list keeps the copies reachable however many arguments there are. */
    Value a = new_list(in, t->call->nargs);
    for (int i = 0; i < t->call->nargs; i++) {
        Value c = copy_value(in, t->args[i]);
        a.u.o->u.v[i] = c;
    }
    t->result = apply_call(in, t->call, a.u.o->u.v);
    a.u.o->n = 0; /* apply_call consumed them */
    decref(in, a);
}

static void *task_thread(void *arg) {
    Task *t = arg;
    char here;
    t->in.stack_limit = (uintptr_t)&here - (TASK_STACK - TASK_STACK / 8);
    t->ok = interp_protect(&t->in, task_body, t);
    return NULL;
}

static Task *start_task(Interp *in, Expr *call, Value *args, int64_t index, uint64_t steps, size_t mem) {
    Task *t = xmalloc(sizeof *t);
    memset(t, 0, sizeof *t);
    interp_init(&t->in, in->prog, in->host);
    t->in.max_steps = steps;
    t->in.max_mem = mem;
    t->in.max_depth = in->max_depth;
    t->in.task = arena_printf("%s%s%d.%lld", in->task, *in->task ? "/" : "", in->groups, (long long)index);
    t->in.task_depth = in->task_depth + 1;
    t->in.buffered = true;
    t->in.root_mod = in->depth ? in->frames[in->depth - 1].d->mod : in->root_mod;
    t->in.stack_limit = in->stack_limit;
    atomic_init(&t->cancel.on, false);
    t->cancel.up = in->cancel;
    t->in.cancel = &t->cancel;
    t->call = call;
    t->args = args;
    if (in->task_depth < THREAD_DEPTH) {
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        t->threaded = pthread_attr_setstacksize(&attr, TASK_STACK) == 0 &&
                      pthread_create(&t->thread, &attr, task_thread, t) == 0;
        pthread_attr_destroy(&attr);
    }
    /* Without a thread the task runs here and now, with the same result. */
    if (!t->threaded) t->ok = interp_protect(&t->in, task_body, t);
    return t;
}

static void end_task(Task *t) {
    interp_free(&t->in);
    buf_free(&t->in.out);
    buf_free(&t->in.err);
    free(t);
}

typedef struct {
    Task *t;
    Value list;
    int64_t index;
} Take;

static void take_result(Interp *in, void *arg) {
    Take *k = arg;
    pass_output(in, &k->t->in);
    Value v = copy_value(in, k->t->result);
    k->list.u.o->u.v[k->index] = v;
}

Value run_tasks(Interp *in, Expr **calls, bool single, Value *args, const int *first, int64_t n) {
    Value results = new_list(in, n);
    if (n == 0) return results;
    Task *live[WINDOW];
    int64_t started = 0, joined = 0;
    int64_t window = in->task_depth < THREAD_DEPTH ? WINDOW : 1;
    /* Every task gets the same limits, whatever the others have used so far. */
    uint64_t steps = in->max_steps - in->steps, used = 0;
    size_t mem = (in->max_mem - in->mem) / (size_t)(n < WINDOW ? n : WINDOW);
    Fault f = {0};
    in->groups++;
    while (joined < n && !f.kind) {
        while (started < n && started < joined + window) {
            Expr *call = calls[single ? 0 : started];
            Value *a = args + (single ? started * call->nargs : first[started]);
            live[started % WINDOW] = start_task(in, call, a, started, steps, mem);
            started++;
        }
        Task *t = live[joined % WINDOW];
        if (t->threaded) pthread_join(t->thread, NULL);
        used += t->in.steps;
        if (!t->ok) {
            pass_output(in, &t->in);
            f = t->in.fault;
        } else {
            Take k = {t, results, joined};
            uint64_t before = in->steps;
            if (!interp_protect(in, take_result, &k)) f = in->fault;
            in->steps = before; /* counted below, together */
            if (!f.kind && used > steps) {
                f = t->in.fault;
                f.kind = "step_limit";
                f.message = "the tasks together used the steps that were left";
                f.mod = NULL;
            }
        }
        end_task(t);
        joined++;
    }
    for (int64_t i = joined; i < started; i++) atomic_store(&live[i % WINDOW]->cancel.on, true);
    for (int64_t i = joined; i < started; i++) {
        Task *t = live[i % WINDOW];
        if (t->threaded) pthread_join(t->thread, NULL);
        end_task(t);
    }
    if (f.kind) pass_fault(in, &f);
    in->steps += used;
    return results;
}
