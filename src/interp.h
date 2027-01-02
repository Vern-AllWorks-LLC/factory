/* Factory: values, the evaluator and its host interface.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_INTERP_H
#define FACTORY_INTERP_H

#include <setjmp.h>
#include <stdatomic.h>

#include "builtins.h"

typedef enum { V_UNIT, V_INT, V_FLOAT, V_BOOL, V_TAG, V_OBJ } ValueKind;
typedef struct Obj Obj;

/* The checker fixes every type, so a value only records what memory
 * management needs. V_TAG is a variant without fields. */
typedef struct {
    ValueKind k;
    uint32_t head; /* in a map, the start of a key that is a text: see map_find */
    union {
        int64_t i;
        double f;
        Obj *o;
    } u;
} Value;

typedef enum { O_TEXT, O_LIST, O_INTS, O_FLOATS, O_BOOLS, O_MAP, O_AGG, O_CAP, O_BYTES, O_MARK } ObjKind;

/* Values are immutable and therefore acyclic, so reference counting is exact.
 * An object with one reference may be updated in place. */
struct Obj {
    Obj *prev, *next; /* all live objects, newest first */
    int64_t rc;
    ObjKind kind;
    union {
        int tag;      /* variant or capability kind */
        bool tree;    /* for O_MAP, whether it is a large one: see maps.h */
    };
    int64_t n, cap;   /* bytes, items, map entries or fields */
    union {
        int64_t chars; /* code points, for O_TEXT */
        int64_t last;  /* for O_MAP, where a key was last; only a guess */
    };
    union {
        Value *v;     /* small maps hold sorted key/value pairs */
        struct Tree *tree;
        char *s;
        /* Lists of numbers and truth values hold just these: O_INTS, O_FLOATS
         * and O_BOOLS. Compiled programs rely on it. Only a list that never had
         * an item may be an O_LIST whatever its type; the first one decides. */
        int64_t *i;
        double *f;
        bool *b;
    } u;
};

#define FRAME_ARGS 4

/* A call in progress. The interpreter has the variables of the function on its
 * stack, from `base`. A compiled function keeps them itself; its base is -1, and
 * what it was called with is here, or in `more` if that is too much. */
typedef struct {
    Decl *d;
    Expr *site; /* the call expression, in the caller's module */
    int base;
    union {
        Value a[FRAME_ARGS];
        Value *more;
    };
    int64_t measure[MAX_MEASURE];
} Frame;

/* An HTTP exchange that a loop is reading. */
typedef struct Stream Stream;

typedef struct {
    const char *kind;
    const char *message;
    Module *mod;
    int start, end;
    const char *contract;      /* source of the clause that failed */
    const char *left, *right;  /* operands of a failed comparison */
    const char *trace;         /* JSON array, innermost call first */
} Fault;

typedef struct Host Host;

/* A task stops when it or any task around it is cancelled. */
typedef struct Cancel {
    atomic_bool on;
    int64_t deadline; /* on the monotonic clock, in milliseconds; 0 for none */
    struct Cancel *up;
} Cancel;

typedef struct {
    Program *prog;
    Host *host;
    Obj *objs;
    size_t mem, max_mem;
    uint64_t steps, max_steps;
    uint64_t limit; /* as max_steps, but 0 if the clock or another task can stop this one */
    int max_depth;
    Value *stack;
    int sp, stack_cap;
    Frame *frames, *top, *frames_end; /* `top` is where the next one goes */
    jmp_buf *handler;
    Expr *cur; /* the operation in progress, for fault locations */
    Module *cur_mod; /* where that is, unless the expression knows it */
    Fault fault;
    Value ret;

    /* A program is a tree of tasks; the root's name is empty. */
    const char *task;
    int task_depth, groups;
    Stream *streams; /* open ones, newest first */
    unsigned ticks;  /* the clock is read once in many steps */
    Cancel *cancel;
    Module *root_mod;  /* where the task was started, for faults outside any call */
    uintptr_t stack_limit; /* lowest usable address of this thread's stack */
    bool buffered;     /* console output waits until the parent takes it */
    Buf out, err;
    uint64_t seq;      /* effects performed by this task */
    int journal_pos;
    uint64_t rng;
    bool rng_ready;
    /* Without a seed, numbers come from the system, which cannot be predicted. */
    uint64_t pool[32];
    int pool_left;
    struct Pattern *patterns; /* regular expressions that were used, the last one first */
    Obj *letters[128]; /* texts of one ASCII character, which are made once */

    /* Where objects come from. Cells are used again, and only given back all together. */
    struct Cell *cells;      /* free ones */
    struct Slab *slabs;      /* the newest first */
    size_t slab_left;        /* cells at the end of the newest that were never used */
} Interp;

#define DEFAULT_MAX_STEPS 1000000000u
#define DEFAULT_MAX_MEM ((size_t)512 << 20)
#define DEFAULT_MAX_DEPTH 10000

void interp_init(Interp *in, Program *p, Host *host);
void interp_free(Interp *in);

/* For functions of the standard library that live elsewhere. */
NORETURN void bad_argument(Interp *in, const char *msg);
int text_cmp(Obj *a, Obj *b);
/* Count memory and the steps for it, or raise the fault that there is no more. */
void take_mem(Interp *in, size_t n);
/* Room for this many items, which is counted. */
void obj_reserve(Interp *in, Obj *o, int64_t cap);
/* Add to the end of a text that nobody else has yet. */
void text_add(Interp *in, Obj *o, const char *s, size_t n);
/* Release every object, whether or not a fault left it referenced. */
void interp_reset(Interp *in);

/* Run fn(arg). On a fault, undo the stack, free what fn allocated, fill
 * in->fault and return false. */
bool interp_protect(Interp *in, void (*fn)(Interp *, void *), void *arg);
NORETURN void raise_fault(Interp *in, const char *kind, Module *m, int start, int end,
                          const char *fmt, ...) PRINTF_LIKE(6, 7);
void fault_json(Buf *b, Fault *f);
void fault_text(Buf *b, Fault *f);

/* Raise a fault that happened in a finished task, adding the callers here. */
NORETURN void pass_fault(Interp *in, Fault *f);

/* A compiled function. It consumes its arguments. */
typedef Value (*NativeFn)(Interp *in, Value *args, Expr *site);

/* Takes ownership of the arguments. */
Value call_function(Interp *in, Decl *d, Value *args, Expr *site);
/* Whether a value satisfies a refinement. Borrows the value. */
bool refinement_holds(Interp *in, Decl *d, Value v);
/* Perform a checked call on evaluated arguments, which it consumes. */
Value apply_call(Interp *in, Expr *e, Value *args);
bool requires_hold(Interp *in, Decl *d, Value *args);

/* Charge work and check limits. */
void charge(Interp *in, uint64_t steps);
void guard_stack(Interp *in);
bool interp_cancelled(Interp *in);
/* Raise the fault for a run or task that must stop. */
NORETURN void raise_cancelled(Interp *in);
extern _Thread_local uintptr_t main_stack_limit;

/* Value construction. new_agg and new_list start with unit fields. */
Value v_int(int64_t i);
Value v_bool(bool b);
Value v_float(double f);
Value v_unit(void);
Value v_tag(int tag);
Value new_text(Interp *in, const char *s, size_t n);
Value new_bytes(Interp *in, const char *s, size_t n);
Value new_list(Interp *in, int64_t n);
/* How a list with items of this type keeps them, and such a list, filled with zeros. */
ObjKind list_kind(Type *item);
Value new_items(Interp *in, ObjKind kind, int64_t n);
Value new_map(Interp *in);
Value new_agg(Interp *in, int tag, int n);
Value new_cap(Interp *in, int cap, const char *prefix);
Value v_some(Interp *in, Value v);
Value v_ok(Interp *in, Value v);
Value v_err(Interp *in, const char *msg);
Value incref(Value v);
void decref(Interp *in, Value v);
void list_push(Interp *in, Obj *list, Value item);

/* An item of any list, or a field. It still belongs to the object. */
static inline Value list_item(const Obj *o, int64_t i) {
    switch (o->kind) {
    case O_INTS: return (Value){.k = V_INT, .u.i = o->u.i[i]};
    case O_FLOATS: return (Value){.k = V_FLOAT, .u.f = o->u.f[i]};
    case O_BOOLS: return (Value){.k = V_BOOL, .u.i = o->u.b[i]};
    default: return o->u.v[i];
    }
}

/* Takes ownership of the item, but does not release what was there. */
static inline void list_put(Obj *o, int64_t i, Value item) {
    switch (o->kind) {
    case O_INTS: o->u.i[i] = item.u.i; break;
    case O_FLOATS: o->u.f[i] = item.u.f; break;
    case O_BOOLS: o->u.b[i] = item.u.i != 0; break;
    default: o->u.v[i] = item;
    }
}
/* The key must be greater than every key in the map. */
void map_append(Interp *in, Obj *map, Value key, Value val);
void map_put(Interp *in, Obj *map, Value key, Value val);
bool value_equal(Interp *in, Value a, Value b);
int value_tag(Value v);
Value variant_field(Value v, int i);

/* Factory syntax for a value, cut off after `limit` bytes. */
void show_value(Buf *b, Value v, Type *t, size_t limit);

/* Report calls with literal arguments that must fail. */
void check_static_contracts(Program *p);

#endif
