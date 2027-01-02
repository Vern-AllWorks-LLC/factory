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
#include "maps.h"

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
    Heap *heap;
} Task;

/* Deep copy into another heap. Reads the source without touching its counts. */
static Value copy_value(Interp *to, Value v) {
    if (v.k != V_OBJ) return v;
    guard_stack(to);
    Obj *o = v.u.o;
    Value r;
    switch (o->kind) {
    case O_TEXT: return new_text(to, o->u.s, (size_t)o->n);
    case O_BYTES: return new_bytes(to, o->u.s, (size_t)o->n);
    case O_CAP: return new_cap(to, o->tag, o->u.s);
    case O_AGG:
        r = new_agg(to, o->tag, (int)o->n);
        for (int64_t i = 0; i < o->n; i++) {
            Value c = copy_value(to, o->u.v[i]);
            r.u.o->u.v[i] = c;
        }
        return r;
    case O_INTS: case O_FLOATS: case O_BOOLS:
        r = new_items(to, o->kind, o->n);
        if (o->n) memcpy(r.u.o->u.s, o->u.s, (size_t)o->n * (o->kind == O_BOOLS ? sizeof *o->u.b : sizeof *o->u.i));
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
        for (MapPlace at = {0, 0};;) {
            Value *e = map_next(o, &at);
            if (!e) return r;
            Value k = copy_value(to, e[0]), x = copy_value(to, e[1]);
            map_append(to, r.u.o, k, x);
        }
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
    heap_use(t->heap);
    t->in.stack_limit = (uintptr_t)&here - (TASK_STACK - TASK_STACK / 8);
    t->ok = interp_protect(&t->in, task_body, t);
    return NULL;
}

static Task *start_task(Interp *in, Expr *call, Value *args, int64_t index, uint64_t steps, size_t mem, int64_t deadline) {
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
    t->cancel.deadline = deadline;
    t->cancel.up = in->cancel;
    t->in.cancel = &t->cancel;
    t->heap = heap_current();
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
    bool option;
} Take;

static void take_result(Interp *in, void *arg) {
    Take *k = arg;
    pass_output(in, &k->t->in);
    Value v = copy_value(in, k->t->result);
    if (k->option) v = v_some(in, v);
    list_put(k->list.u.o, k->index, v);
}

Value run_tasks(Interp *in, Expr **calls, bool single, Value *args, const int *first, int64_t n, int64_t within) {
    /* The results of one call for many items are a list of the program. */
    Value results = new_items(in, single && !within ? list_kind(calls[0]->type) : O_LIST, n);
    if (n == 0) return results;
    Task *live[WINDOW];
    int64_t started = 0, joined = 0;
    int64_t window = in->task_depth < THREAD_DEPTH ? WINDOW : 1;
    /* Every task gets the same limits, whatever the others have used so far. */
    uint64_t steps = in->max_steps - in->steps, used = 0;
    size_t mem = (in->max_mem - in->mem) / (size_t)(n < WINDOW ? n : WINDOW);
    Fault f = {0};
    in->groups++;
    /* Which tasks were too late is a fact about the outside world: it is
     * recorded, and a replay takes it from the journal instead of the clock. */
    bool *late = NULL, replayed = false;
    int64_t deadline = 0;
    if (within) {
        late = xmalloc((size_t)n);
        memset(late, 0, (size_t)n);
        replayed = recall_late(in, within, n, late);
        if (!replayed && !add_i64(os_monotonic_ms(), within, &deadline)) deadline = INT64_MAX;
    }
    while (joined < n && !f.kind) {
        while (started < n && started < joined + window) {
            Expr *call = calls[single ? 0 : started];
            Value *a = args + (single ? started * call->nargs : first[started]);
            if (within && !replayed && os_monotonic_ms() >= deadline) late[started] = true;
            live[started % WINDOW] = late && late[started] ? NULL : start_task(in, call, a, started, steps, mem, deadline);
            started++;
        }
        Task *t = live[joined % WINDOW];
        if (!t) {
            results.u.o->u.v[joined++] = v_tag(0);
            continue;
        }
        if (t->threaded) pthread_join(t->thread, NULL);
        if (!t->ok && deadline && strcmp(t->in.fault.kind, "cancelled") == 0 && !interp_cancelled(in)) {
            /* It leaves no trace, so that what follows does not depend on how far it got. */
            late[joined] = true;
            end_task(t);
            results.u.o->u.v[joined++] = v_tag(0);
            continue;
        }
        used += t->in.steps;
        if (!t->ok) {
            pass_output(in, &t->in);
            f = t->in.fault;
        } else {
            Take k = {t, results, joined, within != 0};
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
    for (int64_t i = joined; i < started; i++)
        if (live[i % WINDOW]) atomic_store(&live[i % WINDOW]->cancel.on, true);
    for (int64_t i = joined; i < started; i++) {
        Task *t = live[i % WINDOW];
        if (!t) continue;
        if (t->threaded) pthread_join(t->thread, NULL);
        end_task(t);
    }
    const char *failed = NULL;
    if (within && !replayed) failed = record_late(in, within, n, late);
    free(late);
    if (f.kind) {
        /* If this task must stop too, that is the reason, not its child. */
        if (strcmp(f.kind, "cancelled") == 0 && interp_cancelled(in)) raise_cancelled(in);
        pass_fault(in, &f);
    }
    if (failed) raise_fault(in, "journal_failed", NULL, 0, 0, "%s", failed);
    in->steps += used;
    return results;
}
