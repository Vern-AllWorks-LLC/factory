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
void native_room(Interp *in);
void native_begin(Interp *in, int n);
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
        if (N_RARE((in)->steps > (in)->limit)) native_charge(in);                              \
    } while (0)

/* The operation in progress, for the location of a fault. */
#define N_AT(in, e) ((in)->cur = (e))

/* A function with loops keeps the steps and the location in variables of its own,
 * and looks at the limit only once in each round of a loop: if what is left is
 * more than all steps that are written in the function, no step before the next
 * round can reach it. Otherwise it is `tight`, and every step is checked, so that
 * the limit is reached in the same place as in the interpreter. Whoever is called
 * needs the true numbers and may change them: N_OUT before, N_BACK after. */
#define N_LOCAL(in, written)                                                                         \
    uint64_t steps = (in)->steps;                                                                    \
    const uint64_t calm = (in)->max_steps > (written) ? (in)->max_steps - (written) : 0;             \
    bool tight = steps > calm;                                                                       \
    int last = -1 /* the expression in progress, if it is one of this function */
#define N_OUT(in)                                                                                    \
    do {                                                                                             \
        (in)->steps = steps;                                                                         \
        if (last >= 0) N_AT(in, X[last]);                                                            \
    } while (0)
#define N_BACK(in) (steps = (in)->steps, tight = steps > calm, last = -1)
#define N_COUNT(n)                                                                                   \
    do {                                                                                             \
        steps += (n);                                                                                \
        if (N_RARE(tight) && steps > in->max_steps) {                                                \
            N_OUT(in);                                                                               \
            native_charge(in);                                                                       \
        }                                                                                            \
    } while (0)
#define N_ROUND()                                                                                    \
    do {                                                                                             \
        tight = steps > calm;                                                                        \
        if (N_RARE(in->cancel != NULL)) {                                                            \
            N_OUT(in);                                                                               \
            native_charge(in);                                                                       \
        }                                                                                            \
    } while (0)

/* How far the stack has come. A function that asks for its frame address instead
 * could not be inlined. */
static inline uintptr_t n_stack(void) {
#if defined(__x86_64__)
    uintptr_t p;
    __asm__("mov %%rsp, %0" : "=r"(p));
    return p;
#elif defined(__aarch64__)
    uintptr_t p;
    __asm__("mov %0, sp" : "=r"(p));
    return p;
#else
    return (uintptr_t)__builtin_frame_address(0);
#endif
}

/* The frame of a call, for limits and traces. The function then puts its
 * arguments there, which still belong to it, and counts its first steps with
 * N_BEGIN: the one for the call, and the next if nothing can fail in between. */
static inline Frame *n_enter(Interp *in, Decl *d, Expr *site) {
    if (N_RARE(in->top >= in->frames_end || n_stack() < in->stack_limit)) native_room(in);
    Frame *f = in->top++;
    f->d = d;
    f->site = site;
    f->base = -1;
    return f;
}
#define N_BEGIN(in, n)                                                                         \
    do {                                                                                       \
        (in)->steps += (n);                                                                    \
        if (N_RARE((in)->steps > (in)->limit)) native_begin(in, n);                            \
    } while (0)

static inline void n_leave(Interp *in) { in->top--; }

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
