/* Factory: what compiled programs are made of.
 *
 * `factory build` writes one C function for each Factory function and links it
 * with the ordinary runtime. The program carries its own source, which is
 * checked again when it starts: types, contracts and locations come from there,
 * so that faults and JSON are the same as in the interpreter.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_NATIVE_H
#define FACTORY_NATIVE_H

#include <math.h>

#include "host.h"
#include "parallel.h"

typedef struct {
    const SourceFile *files; /* the first is the root */
    int nfiles;
    void (*const *functions)(void); /* one NativeFn for each compiled function, in order */
    int nfunctions;
    const char *program_hash;
    const char *const *options;
    int noptions;
    bool tests;
    /* Where the compiled code expects its tables, and how long they are. */
    Decl **decls;
    Expr **exprs;
    Stmt **stmts;
    int nexprs, nstmts;
} NativeImage;

int native_main(const NativeImage *image, int argc, char **argv);

/* The functions to compile, and every expression and statement in them. The
 * compiler and the program number them alike, because both start from the same
 * source. */
typedef struct {
    VEC(Decl *) decls;
    VEC(Expr *) exprs;
    VEC(Stmt *) stmts;
} NativeTables;

void native_tables(Program *p, bool tests, NativeTables *t);

void native_charge(Interp *in);
void native_room(Interp *in, int slots);
Value native_const(Interp *in, Expr *e);
Value native_concat(Interp *in, Expr *e, Value a, Value b);
Value native_refine(Interp *in, Expr *e, Value v);
bool native_map_has(Interp *in, Expr *e, Value m, Value key);
Value native_map_get(Interp *in, Expr *e, Value m, Value key);
bool native_map_find(Interp *in, Expr *e, Value m, Value key, Value *value);
Value native_map_set(Interp *in, Expr *e, Value m, Value key, Value value);
bool native_is_text(Value v, const char *s, int64_t n);
Value native_letter(Interp *in, Value text, size_t *at);
int64_t native_within(Interp *in, Expr *e, int64_t ms);
Value native_task_arguments(Interp *in, int64_t n, int nargs);
void check_call_measure(Interp *in, Decl *d, Expr *site);
void check_loop_measure(Interp *in, Stmt *s, const int64_t *now, int64_t *last, bool first);
NORETURN void native_arithmetic(Interp *in, Expr *e, int64_t a, int64_t b);
NORETURN void native_index(Interp *in, Expr *e, int64_t i, int64_t n);
NORETURN void native_hole(Interp *in, Expr *e);
NORETURN void native_requires(Interp *in, Decl *d, int i, Expr *site, Value a, Value b);
NORETURN void native_ensures(Interp *in, Decl *d, int i, Value result, Value a, Value b);
NORETURN void native_invariant(Interp *in, Stmt *s, int i, Value a, Value b);
NORETURN void native_expect(Interp *in, Stmt *s, Value a, Value b);

/* Small operations, written out so that the C compiler can see through them. */

#define N_UNIT ((Value){.k = V_UNIT, .u.i = 0})
#define N_INT(x) ((Value){.k = V_INT, .u.i = (x)})
#define N_BOOL(x) ((Value){.k = V_BOOL, .u.i = (x)})
#define N_FLOAT(x) ((Value){.k = V_FLOAT, .u.f = (x)})
#define N_RARE(x) __builtin_expect(!!(x), 0)

/* The same count as in the interpreter, so limits mean the same. */
#define N_STEP(in, n)                                                                          \
    do {                                                                                       \
        (in)->steps += (n);                                                                    \
        if (N_RARE((in)->steps > (in)->max_steps || (in)->cancel != NULL)) native_charge(in);  \
    } while (0)

/* The operation in progress, for the location of a fault. The function that it
 * is in has the innermost frame. */
#define N_AT(in, e, d) ((in)->cur = (e), (in)->cur_mod = (d)->mod)

/* The frame of a call, for limits and traces. Its slots hold the arguments,
 * which the caller of this fills in at once; they still belong to the function. */
static inline Value *n_enter(Interp *in, Decl *d, Expr *site, int slots) {
    if (N_RARE((uintptr_t)__builtin_frame_address(0) < in->stack_limit || in->depth >= in->max_depth ||
               in->depth >= in->frames_cap || slots > in->stack_cap - in->sp))
        native_room(in, slots);
    Frame *f = &in->frames[in->depth++];
    Value *args = in->stack + in->sp;
    f->d = d;
    f->base = in->sp;
    f->site = site;
    in->sp += slots;
    return args;
}

static inline void n_leave(Interp *in, int slots) {
    in->depth--;
    in->sp -= slots;
}

static inline Value n_keep(Value v) {
    if (v.k == V_OBJ) v.u.o->rc++;
    return v;
}

static inline void n_drop(Interp *in, Value v) {
    if (v.k != V_OBJ) return;
    if (v.u.o->rc > 1) v.u.o->rc--;
    else decref(in, v);
}

static inline int n_tag(Value v) { return v.k == V_OBJ ? v.u.o->tag : (int)v.u.i; }

#endif
