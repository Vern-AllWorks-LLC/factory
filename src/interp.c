/* Factory: the evaluator.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include "interp.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "foreign.h"
#include "host.h"
#include "json.h"
#include "maps.h"
#include "patterns.h"
#include "parallel.h"
#include "query.h"

_Thread_local uintptr_t main_stack_limit;

/* Objects that hold bytes rather than values. */
static bool raw(Obj *o) { return o->kind == O_TEXT || o->kind == O_CAP || o->kind == O_BYTES; }
/* Lists that hold plain numbers or truth values. */
static bool packed(Obj *o) { return o->kind == O_INTS || o->kind == O_FLOATS || o->kind == O_BOOLS; }

static size_t item_size(Obj *o) {
    switch (o->kind) {
    case O_TEXT: case O_CAP: case O_BYTES: case O_BOOLS: return 1;
    case O_INTS: case O_FLOATS: return 8;
    case O_MAP: return 2 * sizeof(Value);
    default: return sizeof(Value);
    }
}

/* What an object takes besides itself. */
static size_t content_size(Obj *o) { return o->kind == O_MAP && o->tree ? tree_size(o) : (size_t)o->cap * item_size(o); }

/* ---- memory ----
 *
 * Every object is a cell of one size with some room behind it, where short
 * texts, lists and records have their contents. Others have them elsewhere.
 * This does not change what is counted. Maps never use the room. */

typedef struct Cell {
    union {
        Obj o;
        struct Cell *next; /* while it is free */
    };
    char room[32];
} Cell;

typedef struct Slab {
    struct Slab *next;
    size_t n;
    Cell v[];
} Slab;

enum { SLAB_FIRST = 32, SLAB_MOST = 672 /* about 64 KB */ };

/* For tools that look for mistakes with memory, every object is on its own. */
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define SEPARATE_CELLS
#endif

static bool in_room(const Obj *o) { return o->u.s == ((const Cell *)o)->room; }

static Obj *cell_new(Interp *in) {
    Cell *b = in->cells;
#ifdef SEPARATE_CELLS
    b = xmalloc(sizeof *b);
#else
    if (b) {
        in->cells = b->next;
    } else {
        if (!in->slab_left) {
            size_t n = !in->slabs ? SLAB_FIRST : in->slabs->n * 2 < SLAB_MOST ? in->slabs->n * 2 : SLAB_MOST;
            Slab *s = xmalloc(sizeof *s + n * sizeof *s->v);
            s->next = in->slabs;
            s->n = in->slab_left = n;
            in->slabs = s;
        }
        b = &in->slabs->v[in->slabs->n - in->slab_left--];
    }
#endif
    memset(&b->o, 0, sizeof b->o);
    return &b->o;
}

static void cell_free(Interp *in, Obj *o) {
    Cell *b = (Cell *)o;
#ifdef SEPARATE_CELLS
    (void)in;
    free(b);
#else
    b->next = in->cells;
    in->cells = b;
#endif
}

static void cells_free(Interp *in) {
    for (Slab *s = in->slabs, *next; s; s = next) {
        next = s->next;
        free(s);
    }
    in->slabs = NULL;
    in->cells = NULL;
    in->slab_left = 0;
}

static void obj_free(Interp *in, Obj *o) {
    if (o->kind == O_MAP && o->tree) tree_free(o);
    else if (!in_room(o)) free(o->u.s);
    cell_free(in, o);
}

/* ---- limits and faults ---- */

void guard_stack(Interp *in) {
    char here;
    if ((uintptr_t)&here < in->stack_limit)
        raise_fault(in, "call_depth", NULL, 0, 0, "evaluation is nested too deeply");
}

bool interp_cancelled(Interp *in) {
    int64_t now = 0;
    for (Cancel *c = in->cancel; c; c = c->up) {
        if (atomic_load_explicit(&c->on, memory_order_relaxed)) return true;
        if (c->deadline && (now = now ? now : os_monotonic_ms()) >= c->deadline) return true;
    }
    return false;
}

NORETURN void raise_cancelled(Interp *in) {
    if (in->task_depth == 0) raise_fault(in, "time_limit", NULL, 0, 0, "the run used up its time");
    raise_fault(in, "cancelled", NULL, 0, 0, "the task was cancelled");
}

void charge(Interp *in, uint64_t steps) {
    if (in->cancel) {
        bool stop = false;
        for (Cancel *c = in->cancel; c; c = c->up) stop |= atomic_load_explicit(&c->on, memory_order_relaxed);
        if (stop || (++in->ticks % 256 == 0 && interp_cancelled(in))) raise_cancelled(in);
    }
    in->steps += steps;
    if (in->steps > in->max_steps) {
        in->steps = in->max_steps;
        raise_fault(in, "step_limit", NULL, 0, 0, "the run used its %llu steps",
                    (unsigned long long)in->max_steps);
    }
}

static const char *expr_source(Expr *e) {
    Buf b = {0};
    fmt_expr(&b, e);
    char *s = arena_strn(buf_str(&b), b.len);
    buf_free(&b);
    return s;
}

static const char *shown(Value v, Type *t) {
    Buf b = {0};
    show_value(&b, v, t, 200);
    char *s = arena_strn(buf_str(&b), b.len);
    buf_free(&b);
    return s;
}

#define TRACE_FRAMES 20

/* What the function was called with. */
static const Value *frame_args(Interp *in, const Frame *f) {
    return f->base >= 0 ? in->stack + f->base : f->d->params.n <= FRAME_ARGS ? f->a : f->more;
}

static void build_trace(Interp *in, Fault *f) {
    Buf b = {0};
    buf_putc(&b, '[');
    int shown_frames = 0;
    for (Frame *fr = in->top; fr > in->frames && shown_frames < TRACE_FRAMES;) {
        fr--;
        if (fr->d->kind != D_FN && fr->d->kind != D_TEST) continue;
        buf_puts(&b, shown_frames++ ? ",{\"function\":" : "{\"function\":");
        json_cstr(&b, fr->d->name);
        buf_puts(&b, ",\"arguments\":{");
        bool first = true;
        const Value *args = frame_args(in, fr);
        for (int j = 0; j < fr->d->params.n; j++) {
            Param *p = &fr->d->params.v[j];
            if (p->te->type->kind == TY_CAP) continue;
            if (!first) buf_putc(&b, ',');
            first = false;
            json_cstr(&b, p->name);
            buf_putc(&b, ':');
            json_cstr(&b, shown(args[j], p->te->type));
        }
        buf_putc(&b, '}');
        Module *m = fr > in->frames ? fr[-1].d->mod : in->root_mod;
        if (fr->site && m) {
            int line, col;
            line_col(m->src, m->len, fr->site->start, &line, &col);
            buf_puts(&b, ",\"called_from\":");
            json_cstr(&b, arena_printf("%s:%d:%d", m->path, line, col));
        }
        buf_putc(&b, '}');
    }
    buf_putc(&b, ']');
    f->trace = arena_strn(buf_str(&b), b.len);
    buf_free(&b);
}

NORETURN void raise_fault(Interp *in, const char *kind, Module *m, int start, int end, const char *fmt, ...) {
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    size_t n = strlen(msg);
    while (n > 0 && utf8_count(msg, n) < 0) n--;
    if (!m && in->cur) {
        m = in->cur->home ? in->cur->home : in->cur_mod;
        start = in->cur->start;
        end = in->cur->end;
    }
    /* `contract`, `left` and `right` are set by the caller beforehand. */
    in->fault.kind = kind;
    in->fault.message = arena_strn(msg, n);
    in->fault.mod = m;
    in->fault.start = start;
    in->fault.end = end;
    build_trace(in, &in->fault);
    if (!in->handler) {
        fprintf(stderr, "factory: internal error: unhandled fault: %s\n", msg);
        exit(70);
    }
    longjmp(*in->handler, 1);
}

NORETURN void pass_fault(Interp *in, Fault *f) {
    const char *inner = f->trace;
    in->fault = *f;
    if (!in->fault.mod && in->cur) {
        in->fault.mod = in->cur->home ? in->cur->home : in->cur_mod;
        in->fault.start = in->cur->start;
        in->fault.end = in->cur->end;
    }
    build_trace(in, &in->fault);
    /* Join the two arrays. */
    if (inner && strcmp(inner, "[]") != 0)
        in->fault.trace = strcmp(in->fault.trace, "[]") == 0
                              ? inner
                              : arena_printf("%.*s,%s", (int)strlen(inner) - 1, inner, in->fault.trace + 1);
    longjmp(*in->handler, 1);
}

void fault_json(Buf *b, Fault *f) {
    buf_printf(b, "{\"kind\":\"%s\",\"message\":", f->kind);
    json_cstr(b, f->message);
    if (f->mod) {
        int l1, c1;
        line_col(f->mod->src, f->mod->len, f->start, &l1, &c1);
        buf_puts(b, ",\"file\":");
        json_cstr(b, f->mod->path);
        const char *node = node_at(f->mod, f->start, f->end);
        if (node) {
            buf_puts(b, ",\"node\":");
            json_cstr(b, node);
        }
        buf_printf(b, ",\"span\":{\"start\":%d,\"end\":%d,\"line\":%d,\"column\":%d}", f->start, f->end, l1, c1);
    }
    if (f->contract) {
        buf_puts(b, ",\"contract\":");
        json_cstr(b, f->contract);
    }
    if (f->left) {
        buf_puts(b, ",\"left\":");
        json_cstr(b, f->left);
        buf_puts(b, ",\"right\":");
        json_cstr(b, f->right);
    }
    buf_printf(b, ",\"trace\":%s}", f->trace);
}

void fault_text(Buf *b, Fault *f) {
    if (f->mod) {
        int line, col;
        line_col(f->mod->src, f->mod->len, f->start, &line, &col);
        buf_printf(b, "%s:%d:%d: ", f->mod->path, line, col);
    }
    buf_printf(b, "fault[%s]: %s\n", f->kind, f->message);
    if (f->contract) buf_printf(b, "    contract: %s\n", f->contract);
    if (f->left) buf_printf(b, "    left:  %s\n    right: %s\n", f->left, f->right);
    if (f->trace && strcmp(f->trace, "[]") != 0) buf_printf(b, "    trace: %s\n", f->trace);
}

bool interp_protect(Interp *in, void (*fn)(Interp *, void *), void *arg) {
    jmp_buf here;
    jmp_buf *volatile outer = in->handler;
    volatile int sp = in->sp;
    volatile ptrdiff_t depth = in->top - in->frames;
    Stream *volatile streams = in->streams;
    /* Everything allocated after the mark belongs to fn. */
    Obj *mark = cell_new(in);
    mark->kind = O_MARK;
    mark->next = in->objs;
    if (in->objs) in->objs->prev = mark;
    in->objs = mark;
    memset(&in->fault, 0, sizeof in->fault);
    in->limit = in->cancel ? 0 : in->max_steps;
    volatile bool ok = false;
    if (setjmp(here) == 0) {
        in->handler = &here;
        fn(in, arg);
        ok = true;
    }
    in->handler = outer;
    if (!ok) {
        memset(in->letters, 0, sizeof in->letters); /* some may be freed here */
        while (in->streams != streams) stream_abandon(in);
        while (in->objs != mark) {
            Obj *o = in->objs;
            in->objs = o->next;
            if (o->kind != O_MARK) in->mem -= sizeof *o + content_size(o);
            obj_free(in, o);
        }
        mark->prev = NULL;
        in->sp = sp;
        in->top = in->frames + depth;
        in->ret = v_unit();
        in->cur = NULL;
    }
    if (mark->prev) mark->prev->next = mark->next;
    else in->objs = mark->next;
    if (mark->next) mark->next->prev = mark->prev;
    cell_free(in, mark);
    return ok;
}

void interp_init(Interp *in, Program *p, Host *host) {
    memset(in, 0, sizeof *in);
    in->prog = p;
    in->host = host;
    in->max_steps = DEFAULT_MAX_STEPS;
    in->max_mem = DEFAULT_MAX_MEM;
    in->max_depth = DEFAULT_MAX_DEPTH;
    in->ret = v_unit();
    in->task = "";
    in->stack_limit = main_stack_limit;
}

void interp_reset(Interp *in) {
    while (in->objs) {
        Obj *o = in->objs;
        in->objs = o->next;
        obj_free(in, o);
    }
    cells_free(in);
    memset(in->letters, 0, sizeof in->letters);
    in->mem = 0;
    in->steps = 0;
    in->sp = 0;
    in->top = in->frames;
    in->ret = v_unit();
}

void interp_free(Interp *in) {
    interp_reset(in);
    patterns_free(in);
    free(in->stack);
    free(in->frames);
}

/* ---- values ---- */

Value v_unit(void) { return (Value){.k = V_UNIT, .u.i = 0}; }
Value v_int(int64_t i) { return (Value){.k = V_INT, .u.i = i}; }
Value v_bool(bool b) { return (Value){.k = V_BOOL, .u.i = b}; }
Value v_float(double f) { return (Value){.k = V_FLOAT, .u.f = f}; }
Value v_tag(int tag) { return (Value){.k = V_TAG, .u.i = tag}; }
static Value v_obj(Obj *o) { return (Value){.k = V_OBJ, .u.o = o}; }

void take_mem(Interp *in, size_t n) {
    if (n > in->max_mem || in->mem > in->max_mem - n)
        raise_fault(in, "memory_limit", NULL, 0, 0, "the run needs more than its %llu MB of memory",
                    (unsigned long long)(in->max_mem >> 20));
    in->mem += n;
    charge(in, n / 64);
}

void obj_reserve(Interp *in, Obj *o, int64_t cap) {
    if (cap <= o->cap) return;
    if (o->cap && cap < o->cap * 2) cap = o->cap * 2;
    size_t item = item_size(o);
    if ((uint64_t)cap > SIZE_MAX / item / 2) take_mem(in, SIZE_MAX);
    take_mem(in, (size_t)(cap - o->cap) * item);
    size_t size = (size_t)cap * item;
    bool room = o->cap ? in_room(o) : o->kind != O_MAP;
    if (room && size <= sizeof((Cell *)o)->room) {
        o->u.s = ((Cell *)o)->room;
    } else if (room && o->cap) {
        char *s = xmalloc(size);
        memcpy(s, o->u.s, (size_t)o->cap * item);
        o->u.s = s;
    } else {
        o->u.s = xrealloc(o->u.s, size);
    }
    o->cap = cap;
}

static Obj *new_obj(Interp *in, ObjKind k, int64_t cap) {
    take_mem(in, sizeof(Obj));
    Obj *o = cell_new(in);
    o->rc = 1;
    o->kind = k;
    o->next = in->objs;
    if (in->objs) in->objs->prev = o;
    in->objs = o;
    obj_reserve(in, o, cap);
    return o;
}

static Value text_take(Interp *in, const char *s, size_t n, int64_t chars) {
    Obj *o = new_obj(in, O_TEXT, (int64_t)n + 1);
    if (n) memcpy(o->u.s, s, n);
    o->u.s[n] = 0;
    o->n = (int64_t)n;
    o->chars = chars;
    return v_obj(o);
}

Value new_text(Interp *in, const char *s, size_t n) { return text_take(in, s, n, utf8_count(s, n)); }

/* The character at *at, as a text, and the place of the next one. */
static Value next_letter(Interp *in, Obj *t, size_t *at) {
    uint32_t cp;
    const char *s = t->u.s + *at;
    unsigned char c = (unsigned char)*s;
    size_t k = c < 128 ? 1 : (size_t)utf8_decode((const unsigned char *)s, (size_t)t->n - *at, &cp);
    *at += k;
    if (c >= 128) return text_take(in, s, k, 1);
    if (!in->letters[c]) in->letters[c] = text_take(in, s, 1, 1).u.o;
    in->letters[c]->rc++;
    return v_obj(in->letters[c]);
}

Value native_letter(Interp *in, Value t, size_t *at) { return next_letter(in, t.u.o, at); }

void text_add(Interp *in, Obj *o, const char *s, size_t n) {
    obj_reserve(in, o, o->n + (int64_t)n + 1);
    if (n) memcpy(o->u.s + o->n, s, n);
    o->n += (int64_t)n;
    o->u.s[o->n] = 0;
    o->chars += utf8_count(s, n);
}

Value new_bytes(Interp *in, const char *s, size_t n) {
    Value v = text_take(in, s, n, 0);
    v.u.o->kind = O_BYTES;
    return v;
}

Value new_list(Interp *in, int64_t n) {
    Obj *o = new_obj(in, O_LIST, n);
    for (int64_t i = 0; i < n; i++) o->u.v[i] = v_unit();
    o->n = n;
    return v_obj(o);
}

ObjKind list_kind(Type *item) {
    while (item->kind == TY_NAMED && item->decl->kind == D_REFINE) item = item->decl->te->type;
    return item->kind == TY_INT ? O_INTS : item->kind == TY_FLOAT ? O_FLOATS : item->kind == TY_BOOL ? O_BOOLS : O_LIST;
}

Value new_items(Interp *in, ObjKind kind, int64_t n) {
    if (kind == O_LIST) return new_list(in, n);
    Obj *o = new_obj(in, kind, n);
    if (n) memset(o->u.s, 0, (size_t)n * item_size(o));
    o->n = n;
    return v_obj(o);
}

Value new_map(Interp *in) { return v_obj(new_obj(in, O_MAP, 0)); }

Value new_agg(Interp *in, int tag, int n) {
    if (n == 0) return v_tag(tag);
    Obj *o = new_obj(in, O_AGG, n);
    for (int i = 0; i < n; i++) o->u.v[i] = v_unit();
    o->n = n;
    o->tag = tag;
    return v_obj(o);
}

Value new_cap(Interp *in, int cap, const char *prefix) {
    size_t n = strlen(prefix);
    Obj *o = new_obj(in, O_CAP, (int64_t)n + 1);
    memcpy(o->u.s, prefix, n + 1);
    o->n = (int64_t)n;
    o->tag = cap;
    return v_obj(o);
}

static Value variant1(Interp *in, int tag, Value v) {
    Value r = new_agg(in, tag, 1);
    r.u.o->u.v[0] = v;
    return r;
}

Value v_some(Interp *in, Value v) { return variant1(in, 1, v); }
Value v_ok(Interp *in, Value v) { return variant1(in, 0, v); }
Value v_err(Interp *in, const char *msg) { return variant1(in, 1, new_text(in, msg, strlen(msg))); }

Value incref(Value v) {
    if (v.k == V_OBJ) v.u.o->rc++;
    return v;
}

/* Iterative, so that freeing a long chain cannot exhaust the stack. */
void decref(Interp *in, Value v) {
    if (v.k != V_OBJ || --v.u.o->rc > 0) return;
    Obj *dead = v.u.o;
#define UNLINK(o)                                    \
    do {                                             \
        if ((o)->prev) (o)->prev->next = (o)->next;  \
        else in->objs = (o)->next;                   \
        if ((o)->next) (o)->next->prev = (o)->prev;  \
    } while (0)
    UNLINK(dead);
    dead->next = NULL;
    while (dead) {
        Obj *o = dead;
        dead = o->next;
#define RELEASE(c)                                                     \
    if ((c).k == V_OBJ && --(c).u.o->rc == 0) {                        \
        UNLINK((c).u.o);                                               \
        (c).u.o->next = dead;                                          \
        dead = (c).u.o;                                                \
    }
        if (o->kind == O_MAP) {
            MapPlace at = {0, 0};
            for (Value *e; (e = map_next(o, &at));) {
                RELEASE(e[0])
                RELEASE(e[1])
            }
        } else if (!raw(o) && !packed(o)) {
            for (int64_t i = 0; i < o->n; i++) RELEASE(o->u.v[i])
        }
#undef RELEASE
        in->mem -= sizeof *o + content_size(o);
        obj_free(in, o);
    }
#undef UNLINK
}

int value_tag(Value v) { return v.k == V_OBJ ? v.u.o->tag : (int)v.u.i; }
Value variant_field(Value v, int i) { return v.u.o->u.v[i]; }

/* The first item that two packed lists of one length do not share, or the length. */
static int64_t first_difference(Obj *x, Obj *y) {
    int64_t i = 0;
    if (x->kind == O_INTS) while (i < x->n && x->u.i[i] == y->u.i[i]) i++;
    else if (x->kind == O_FLOATS) while (i < x->n && x->u.f[i] == y->u.f[i]) i++;
    else while (i < x->n && x->u.b[i] == y->u.b[i]) i++;
    return i;
}

int text_cmp(Obj *a, Obj *b) {
    int64_t n = a->n < b->n ? a->n : b->n;
    int c = memcmp(a->u.s, b->u.s, (size_t)n);
    return c ? (c < 0 ? -1 : 1) : (a->n > b->n) - (a->n < b->n);
}

bool value_equal(Interp *in, Value a, Value b) {
    guard_stack(in);
    charge(in, 1);
    if (a.k != b.k) return false;
    if (a.k == V_FLOAT) return a.u.f == b.u.f;
    if (a.k != V_OBJ) return a.u.i == b.u.i;
    Obj *x = a.u.o, *y = b.u.o;
    if (x == y) return true;
    if (x->n != y->n) return false;
    if (x->kind == O_MAP) {
        MapPlace i = {0, 0}, j = {0, 0};
        for (Value *e, *f; (e = map_next(x, &i)) && (f = map_next(y, &j));)
            if (!value_equal(in, e[0], f[0]) || !value_equal(in, e[1], f[1])) return false;
        return true;
    }
    if (x->tag != y->tag) return false;
    if (raw(x)) {
        charge(in, (uint64_t)x->n / 64);
        return memcmp(x->u.s, y->u.s, (size_t)x->n) == 0;
    }
    if (x->n == 0) return true;
    if (packed(x)) {
        int64_t i = first_difference(x, y);
        charge(in, (uint64_t)(i < x->n ? i + 1 : i)); /* a step for each item, as below */
        return i == x->n;
    }
    for (int64_t i = 0; i < x->n; i++)
        if (!value_equal(in, x->u.v[i], y->u.v[i])) return false;
    return true;
}

/* An object that may be changed in place: the argument itself if it has no
 * other owner, else a shallow copy. Consumes the reference. */
static Obj *own(Interp *in, Value v) {
    Obj *o = v.u.o;
    if (o->rc == 1) return o;
    if (o->kind == O_MAP && o->tree) {
        Obj *copy = new_obj(in, O_MAP, 0);
        tree_copy(in, copy, o);
        o->rc--;
        return copy;
    }
    Obj *c = new_obj(in, o->kind, o->cap ? o->n + 1 : 0);
    c->tag = o->tag;
    c->chars = o->chars;
    if (raw(o)) {
        memcpy(c->u.s, o->u.s, (size_t)o->n + 1);
    } else if (packed(o)) {
        if (o->n) memcpy(c->u.s, o->u.s, (size_t)o->n * item_size(o));
    } else {
        int64_t n = o->kind == O_MAP ? 2 * o->n : o->n;
        for (int64_t i = 0; i < n; i++) c->u.v[i] = incref(o->u.v[i]);
    }
    c->n = o->n;
    o->rc--;
    return c;
}

void list_push(Interp *in, Obj *l, Value item) {
    if (l->cap == 0) l->kind = item.k == V_INT ? O_INTS : item.k == V_FLOAT ? O_FLOATS : item.k == V_BOOL ? O_BOOLS : O_LIST;
    obj_reserve(in, l, l->n + 1);
    list_put(l, l->n++, item);
}

/* ---- showing values ---- */

static void show(Buf *b, Value v, Type *t, size_t limit, int depth);

static void show_fields(Buf *b, Value v, Params *ps, size_t limit, int depth) {
    for (int i = 0; i < ps->n && b->len <= limit; i++) {
        buf_printf(b, "%s%s: ", i ? ", " : "(", ps->v[i].name);
        show(b, variant_field(v, i), ps->v[i].te->type, limit, depth);
    }
    if (ps->n) buf_putc(b, ')');
}

static void show(Buf *b, Value v, Type *t, size_t limit, int depth) {
    if (b->len > limit || depth > 40) {
        buf_puts(b, "...");
        return;
    }
    depth++;
    switch (t->kind) {
    case TY_UNIT: buf_puts(b, "unit"); break;
    case TY_BOOL: buf_puts(b, v.u.i ? "true" : "false"); break;
    case TY_INT: buf_printf(b, "%lld", (long long)v.u.i); break;
    case TY_FLOAT: format_float(b, v.u.f); break;
    case TY_TEXT: {
        Obj *o = v.u.o;
        size_t n = (size_t)o->n;
        bool cut = n > limit;
        if (cut)
            for (n = limit; n > 0 && ((unsigned char)o->u.s[n] & 0xc0) == 0x80;) n--;
        fmt_text_literal(b, o->u.s, n);
        if (cut) buf_puts(b, "...");
        break;
    }
    case TY_BYTES: {
        /* Like a map, bytes have no literal. */
        size_t n = (size_t)v.u.o->n, room = limit - b->len;
        buf_puts(b, "bytes{");
        base64_encode(b, v.u.o->u.s, n < room ? n : room - room % 3);
        buf_puts(b, n < room ? "}" : "...}");
        break;
    }
    case TY_LIST:
        buf_putc(b, '[');
        for (int64_t i = 0; i < v.u.o->n && b->len <= limit; i++) {
            if (i) buf_puts(b, ", ");
            show(b, list_item(v.u.o, i), t->a, limit, depth);
        }
        buf_putc(b, ']');
        break;
    case TY_MAP:
        /* There is no map literal, so this is a description. */
        buf_puts(b, "map{");
        for (MapPlace at = {0, 0}; b->len <= limit;) {
            bool first = !at.block && !at.i;
            Value *e = map_next(v.u.o, &at);
            if (!e) break;
            if (!first) buf_puts(b, ", ");
            show(b, e[0], t->a, limit, depth);
            buf_puts(b, ": ");
            show(b, e[1], t->b, limit, depth);
        }
        buf_putc(b, '}');
        break;
    case TY_OPTION:
    case TY_RESULT: {
        int tag = value_tag(v);
        if (t->kind == TY_OPTION && !tag) {
            buf_puts(b, "None");
            break;
        }
        buf_puts(b, t->kind == TY_OPTION ? "Some(" : tag ? "Err(" : "Ok(");
        show(b, variant_field(v, 0), t->kind == TY_RESULT && tag ? t->b : t->a, limit, depth);
        buf_putc(b, ')');
        break;
    }
    case TY_NAMED: {
        Decl *d = t->decl;
        buf_puts(b, d->name);
        if (d->kind == D_REFINE) {
            buf_putc(b, '(');
            show(b, v, d->te->type, limit, depth);
            buf_putc(b, ')');
        } else if (d->kind == D_RECORD) {
            show_fields(b, v, &d->params, limit, depth);
        } else {
            Variant *var = &d->variants.v[value_tag(v)];
            buf_printf(b, ".%s", var->name);
            show_fields(b, v, &var->fields, limit, depth);
        }
        break;
    }
    default: buf_puts(b, type_name(t));
    }
}

void show_value(Buf *b, Value v, Type *t, size_t limit) { show(b, v, t, b->len + limit, 0); }

/* ---- pure builtins ---- */

NORETURN void bad_argument(Interp *in, const char *msg) {
    raise_fault(in, "invalid_argument", NULL, 0, 0, "%s", msg);
}

static Value finite_float(Interp *in, double d) {
    if (!isfinite(d)) raise_fault(in, "float_range", NULL, 0, 0, "the Float result is not finite");
    return v_float(d);
}

/* Byte offset of a code point index. */
static size_t text_offset(Obj *t, int64_t index) {
    if (t->chars == t->n) return (size_t)index;
    size_t i = 0;
    while (index > 0) {
        i++;
        while (((unsigned char)t->u.s[i] & 0xc0) == 0x80) i++;
        index--;
    }
    return i;
}

/* Byte offset of a part at or after `from`, or -1. */
static int64_t text_find(Obj *t, Obj *part, int64_t from) {
    if (part->n == 0) return from;
    for (int64_t i = from; i + part->n <= t->n; i++) {
        const char *p = memchr(t->u.s + i, part->u.s[0], (size_t)(t->n - part->n - i + 1));
        if (!p) return -1;
        i = p - t->u.s;
        if (memcmp(p, part->u.s, (size_t)part->n) == 0) return i;
    }
    return -1;
}

static int cmp_int(const void *a, const void *b) {
    int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
    return (x > y) - (x < y);
}
static int cmp_text(const void *a, const void *b) {
    return text_cmp(((const Value *)a)->u.o, ((const Value *)b)->u.o);
}

static void check_range(Interp *in, int64_t from, int64_t to, int64_t n) {
    if (from < 0 || to < from || to > n)
        raise_fault(in, "index_out_of_range", NULL, 0, 0,
                    "range %lld..%lld is not within length %lld", (long long)from, (long long)to, (long long)n);
}

static void check_index(Interp *in, int64_t i, int64_t n) {
    if (i < 0 || i >= n)
        raise_fault(in, "index_out_of_range", NULL, 0, 0, "index %lld is not within length %lld", (long long)i,
                    (long long)n);
}

static Value ascii_case(Interp *in, Value t, char from, char to, int delta) {
    Obj *o = own(in, t);
    for (int64_t i = 0; i < o->n; i++)
        if (o->u.s[i] >= from && o->u.s[i] <= to) o->u.s[i] = (char)(o->u.s[i] + delta);
    return v_obj(o);
}

static bool numeric_text(Obj *t, bool is_float) {
    const char *s = t->u.s;
    int64_t i = 0, n = t->n, digits = 0;
    if (i < n && s[i] == '-') i++;
    while (i < n && s[i] >= '0' && s[i] <= '9') i++, digits++;
    if (!digits) return false;
    if (is_float && i < n && s[i] == '.') {
        i++;
        for (digits = 0; i < n && s[i] >= '0' && s[i] <= '9'; i++) digits++;
        if (!digits) return false;
    }
    if (is_float && i < n && (s[i] == 'e' || s[i] == 'E')) {
        i++;
        if (i < n && (s[i] == '-' || s[i] == '+')) i++;
        for (digits = 0; i < n && s[i] >= '0' && s[i] <= '9'; i++) digits++;
        if (!digits) return false;
    }
    return i == n;
}

static Value parse_int_text(Interp *in, Obj *t) {
    if (!numeric_text(t, false)) return v_tag(0);
    int64_t v = 0;
    bool neg = t->u.s[0] == '-';
    for (int64_t i = neg; i < t->n; i++) {
        int d = t->u.s[i] - '0';
        if (!mul_i64(v, 10, &v) || !(neg ? sub_i64(v, d, &v) : add_i64(v, d, &v))) return v_tag(0);
    }
    return v_some(in, v_int(v));
}

static Value split_text(Interp *in, Obj *t, Obj *sep) {
    if (sep->n == 0) bad_argument(in, "text.split needs a separator that is not empty; see text.chars");
    Value r = new_list(in, 0);
    int64_t from = 0;
    for (;;) {
        int64_t at = text_find(t, sep, from), to = at < 0 ? t->n : at;
        list_push(in, r.u.o, new_text(in, t->u.s + from, (size_t)(to - from)));
        if (at < 0) return r;
        from = at + sep->n;
    }
}

/* Take JSON apart without a type for all of it. */
typedef struct {
    Interp *in;
    Obj *list, *name;
    const char *found;
    size_t n;
} JsonPart;

static bool json_part(void *ctx, const char *key, size_t kn, const char *val, size_t vn) {
    JsonPart *p = ctx;
    if (!p->name) {
        list_push(p->in, p->list, new_text(p->in, val, vn));
        return true;
    }
    Buf k = {0};
    if (json_text(key, kn, &k) && k.len == (size_t)p->name->n && memcmp(buf_str(&k), p->name->u.s, k.len) == 0) p->found = val, p->n = vn;
    buf_free(&k);
    return !p->found;
}

static Value json_take(Interp *in, Obj *t, Obj *name) {
    const char *s = t->u.s;
    size_t n = (size_t)t->n;
    if (!json_valid(s, n)) return v_err(in, "not JSON");
    while (n && strchr(" \t\r\n", *s)) s++, n--;
    if (!n || *s != (name ? '{' : '[')) return v_err(in, name ? "not a JSON object" : "not a JSON array");
    Value list = name ? v_unit() : new_list(in, 0);
    JsonPart p = {.in = in, .name = name, .list = name ? NULL : list.u.o};
    json_each(s, n, json_part, &p);
    if (!name) return v_ok(in, list);
    if (p.found) return v_ok(in, new_text(in, p.found, p.n));
    Buf msg = {0};
    buf_puts(&msg, "no field ");
    json_str(&msg, name->u.s, (size_t)name->n);
    Value r = v_err(in, buf_str(&msg));
    buf_free(&msg);
    return r;
}

static Value join_text(Interp *in, Obj *parts, Obj *sep) {
    uint64_t total = 0;
    int64_t chars = 0;
    for (int64_t i = 0; i < parts->n; i++) {
        Obj *p = parts->u.v[i].u.o;
        total += (uint64_t)p->n + (i ? (uint64_t)sep->n : 0);
        chars += p->chars + (i ? sep->chars : 0);
        if (total > in->max_mem) take_mem(in, SIZE_MAX);
    }
    Obj *o = new_obj(in, O_TEXT, (int64_t)total + 1);
    char *w = o->u.s;
    for (int64_t i = 0; i < parts->n; i++) {
        Obj *p = parts->u.v[i].u.o;
        if (i && sep->n) memcpy(w, sep->u.s, (size_t)sep->n), w += sep->n;
        if (p->n) memcpy(w, p->u.s, (size_t)p->n), w += p->n;
    }
    *w = 0;
    o->n = (int64_t)total;
    o->chars = chars;
    return v_obj(o);
}

/* Relative, with no empty, `.` or `..` parts and no NUL: it cannot leave its folder. */
static bool safe_folder(Obj *t) {
    if (t->n == 0 || memchr(t->u.s, 0, (size_t)t->n)) return false;
#ifdef _WIN32
    if (strpbrk(t->u.s, ":\\")) return false; /* drives, streams and the other separator */
#endif
    for (const char *p = t->u.s;;) {
        size_t k = strcspn(p, "/");
        if (k == 0 || (k == 1 && p[0] == '.') || (k == 2 && p[0] == '.' && p[1] == '.')) return false;
        if (!p[k]) return true;
        p += k + 1;
    }
}

/* Take ownership of argument i. */
static Value taken(Value *a, int i) {
    Value v = a[i];
    a[i] = v_unit();
    return v;
}

static void url_encode(Buf *b, Obj *t) {
    for (int64_t i = 0; i < t->n; i++) {
        unsigned char c = (unsigned char)t->u.s[i];
        bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || (c && strchr("-._~", c));
        if (plain) buf_putc(b, (char)c);
        else buf_printf(b, "%%%02X", c);
    }
}

static int hex_digit(char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }

static bool url_decode(Buf *b, Obj *t) {
    for (int64_t i = 0; i < t->n; i++) {
        if (t->u.s[i] != '%') {
            buf_putc(b, t->u.s[i]);
            continue;
        }
        int hi = i + 2 < t->n ? hex_digit(t->u.s[i + 1]) : -1, lo = i + 2 < t->n ? hex_digit(t->u.s[i + 2]) : -1;
        if (hi < 0 || lo < 0) return false;
        buf_putc(b, (char)(hi * 16 + lo));
        i += 2;
    }
    return utf8_count(buf_str(b), b->len) >= 0;
}

static const struct {
    const char *name, *text;
} html_names[] = {{"amp", "&"}, {"lt", "<"}, {"gt", ">"}, {"quot", "\""}, {"apos", "'"}, {"nbsp", "\xc2\xa0"}};

static void html_escape(Buf *b, Obj *t) {
    int64_t from = 0;
    for (int64_t i = 0; i < t->n; i++) {
        char c = t->u.s[i];
        if (c != '\'' && c != '&' && c != '<' && c != '>' && c != '"') continue;
        buf_putn(b, t->u.s + from, (size_t)(i - from));
        from = i + 1;
        if (c == '\'') buf_puts(b, "&#39;");
        for (int k = 0; k < 4; k++)
            if (html_names[k].text[0] == c) buf_printf(b, "&%s;", html_names[k].name);
    }
    buf_putn(b, t->u.s + from, (size_t)(t->n - from));
}

static void html_unescape(Buf *b, Obj *t) {
    const char *s = t->u.s;
    for (int64_t i = 0; i < t->n; i++) {
        const char *end = s[i] == '&' ? memchr(s + i, ';', (size_t)(t->n - i < 12 ? t->n - i : 12)) : NULL;
        if (end) {
            char name[12] = {0}, *stop;
            memcpy(name, s + i + 1, (size_t)(end - s - i - 1));
            const char *text = NULL;
            char enc[5] = {0};
            if (name[0] == '#') {
                bool hex = (name[1] | 32) == 'x';
                const char *digits = name + 1 + hex;
                unsigned long cp = hex_digit(*digits) >= 0 ? strtoul(digits, &stop, hex ? 16 : 10) : 0;
                if (cp && !*stop && cp <= 0x10ffff && utf8_encode((uint32_t)cp, enc)) text = enc;
            }
            for (size_t k = 0; !text && k < sizeof html_names / sizeof *html_names; k++)
                if (strcmp(html_names[k].name, name) == 0) text = html_names[k].text;
            if (text) {
                buf_puts(b, text);
                i = end - s;
                continue;
            }
        }
        buf_putc(b, s[i]);
    }
}

/* Borrows the arguments, except those it takes. */
static Value call_pure(Interp *in, Expr *e, Value *a) {
#define TXT(k) (a[k].u.o)
#define INT(k) (a[k].u.i)
#define FLT(k) (a[k].u.f)
    char tmp[80];
    switch (e->builtin->id) {
    case B_INT_TO_TEXT:
        snprintf(tmp, sizeof tmp, "%lld", (long long)INT(0));
        return new_text(in, tmp, strlen(tmp));
    case B_INT_PARSE: return parse_int_text(in, TXT(0));
    case B_INT_TO_FLOAT: return v_float((double)INT(0));
    case B_INT_RANGE: {
        int64_t n = 0;
        if (INT(1) > INT(0) && !sub_i64(INT(1), INT(0), &n)) take_mem(in, SIZE_MAX);
        if ((uint64_t)n > in->max_mem / sizeof(int64_t)) take_mem(in, SIZE_MAX);
        Value r = new_items(in, O_INTS, n);
        for (int64_t i = 0; i < n; i++) r.u.o->u.i[i] = INT(0) + i;
        return r;
    }
    case B_INT_MIN: return v_int(INT(0) < INT(1) ? INT(0) : INT(1));
    case B_INT_MAX: return v_int(INT(0) > INT(1) ? INT(0) : INT(1));
    case B_INT_ABS:
        if (INT(0) == INT64_MIN) raise_fault(in, "overflow", NULL, 0, 0, "Int overflow in int.abs");
        return v_int(INT(0) < 0 ? -INT(0) : INT(0));
    case B_FLOAT_ADD: return finite_float(in, FLT(0) + FLT(1));
    case B_FLOAT_SUB: return finite_float(in, FLT(0) - FLT(1));
    case B_FLOAT_MUL: return finite_float(in, FLT(0) * FLT(1));
    case B_FLOAT_DIV:
        if (FLT(1) == 0) raise_fault(in, "divide_by_zero", NULL, 0, 0, "Float division by zero");
        return finite_float(in, FLT(0) / FLT(1));
    case B_FLOAT_SQRT:
        if (FLT(0) < 0) bad_argument(in, "square root of a negative number");
        return v_float(sqrt(FLT(0)));
    case B_FLOAT_FLOOR: return v_float(floor(FLT(0)));
    case B_FLOAT_LESS: return v_bool(FLT(0) < FLT(1));
    case B_FLOAT_TO_INT:
        if (!(FLT(0) >= -9223372036854775808.0 && FLT(0) < 9223372036854775808.0)) return v_tag(0);
        return v_some(in, v_int((int64_t)FLT(0)));
    case B_FLOAT_TO_TEXT: {
        Buf b = {0};
        format_float(&b, FLT(0));
        snprintf(tmp, sizeof tmp, "%s", buf_str(&b));
        buf_free(&b);
        return new_text(in, tmp, strlen(tmp));
    }
    case B_FLOAT_PARSE: {
        if (!numeric_text(TXT(0), true)) return v_tag(0);
        double d = strtod(TXT(0)->u.s, NULL);
        return isfinite(d) ? v_some(in, v_float(d)) : v_tag(0);
    }
    case B_BOOL_TO_TEXT: return INT(0) ? new_text(in, "true", 4) : new_text(in, "false", 5);

    case B_TEXT_LENGTH: return v_int(TXT(0)->chars);
    case B_TEXT_SLICE: {
        check_range(in, INT(1), INT(2), TXT(0)->chars);
        size_t from = text_offset(TXT(0), INT(1)), to = text_offset(TXT(0), INT(2));
        return text_take(in, TXT(0)->u.s + from, to - from, INT(2) - INT(1));
    }
    case B_TEXT_SPLIT: return split_text(in, TXT(0), TXT(1));
    case B_TEXT_JOIN: return join_text(in, TXT(0), TXT(1));
    case B_TEXT_CHARS: {
        Obj *t = TXT(0);
        Value r = new_list(in, t->chars);
        size_t off = 0;
        for (int64_t i = 0; i < t->chars; i++) r.u.o->u.v[i] = next_letter(in, t, &off);
        return r;
    }
    case B_TEXT_INDEX_OF: {
        charge(in, (uint64_t)TXT(0)->n / 16);
        int64_t at = text_find(TXT(0), TXT(1), 0);
        return at < 0 ? v_tag(0) : v_some(in, v_int(utf8_count(TXT(0)->u.s, (size_t)at)));
    }
    case B_TEXT_CONTAINS:
        charge(in, (uint64_t)TXT(0)->n / 16);
        return v_bool(text_find(TXT(0), TXT(1), 0) >= 0);
    case B_TEXT_STARTS_WITH:
        return v_bool(TXT(1)->n <= TXT(0)->n && memcmp(TXT(0)->u.s, TXT(1)->u.s, (size_t)TXT(1)->n) == 0);
    case B_TEXT_ENDS_WITH:
        return v_bool(TXT(1)->n <= TXT(0)->n &&
                      memcmp(TXT(0)->u.s + TXT(0)->n - TXT(1)->n, TXT(1)->u.s, (size_t)TXT(1)->n) == 0);
    case B_TEXT_REPLACE: {
        if (TXT(1)->n == 0) bad_argument(in, "text.replace needs an `old` text that is not empty");
        Value parts = split_text(in, TXT(0), TXT(1));
        Value r = join_text(in, parts.u.o, TXT(2));
        decref(in, parts);
        return r;
    }
    case B_TEXT_TRIM: {
        const char *s = TXT(0)->u.s;
        size_t i = 0, n = (size_t)TXT(0)->n;
        while (i < n && (s[i] == ' ' || (s[i] >= '\t' && s[i] <= '\r'))) i++;
        while (n > i && (s[n - 1] == ' ' || (s[n - 1] >= '\t' && s[n - 1] <= '\r'))) n--;
        return new_text(in, s + i, n - i);
    }
    case B_TEXT_LOWER: return ascii_case(in, taken(a, 0), 'A', 'Z', 32);
    case B_TEXT_UPPER: return ascii_case(in, taken(a, 0), 'a', 'z', -32);
    case B_TEXT_COMPARE: return v_int(text_cmp(TXT(0), TXT(1)));
    case B_TEXT_CODE: {
        uint32_t cp;
        if (TXT(0)->n == 0) bad_argument(in, "text.code needs text that is not empty");
        utf8_decode((unsigned char *)TXT(0)->u.s, (size_t)TXT(0)->n, &cp);
        return v_int(cp);
    }
    case B_TEXT_FROM_CODE: {
        char enc[4];
        int k = INT(0) >= 0 && INT(0) <= 0x10ffff ? utf8_encode((uint32_t)INT(0), enc) : 0;
        return k ? v_some(in, new_text(in, enc, (size_t)k)) : v_tag(0);
    }
    case B_URL_ENCODE: case B_URL_DECODE: case B_HTML_ESCAPE: case B_HTML_UNESCAPE: {
        Buf b = {0};
        bool ok = true;
        charge(in, (uint64_t)TXT(0)->n / 16);
        switch (e->builtin->id) {
        case B_URL_ENCODE: url_encode(&b, TXT(0)); break;
        case B_URL_DECODE: ok = url_decode(&b, TXT(0)); break;
        case B_HTML_ESCAPE: html_escape(&b, TXT(0)); break;
        default: html_unescape(&b, TXT(0));
        }
        Value r = ok ? new_text(in, buf_str(&b), b.len) : v_tag(0);
        buf_free(&b);
        return ok && e->builtin->id == B_URL_DECODE ? v_some(in, r) : r;
    }
    case B_FLOAT_FORMAT: {
        if (INT(1) < 0 || INT(1) > 20) bad_argument(in, "float.format needs 0 to 20 decimals");
        Buf b = {0};
        buf_printf(&b, "%.*f", (int)INT(1), FLT(0));
        /* A number that rounds to zero has no sign. */
        const char *s = buf_str(&b);
        if (s[0] == '-' && !strpbrk(s, "123456789")) s++;
        Value r = new_text(in, s, strlen(s));
        buf_free(&b);
        return r;
    }
    case B_TEXT_SHA256: {
        charge(in, (uint64_t)TXT(0)->n / 16);
        sha256_hex(TXT(0)->u.s, (size_t)TXT(0)->n, tmp);
        return new_text(in, tmp, 64);
    }

    case B_BYTES_FROM_TEXT: return new_bytes(in, TXT(0)->u.s, (size_t)TXT(0)->n);
    case B_BYTES_TO_TEXT:
        charge(in, (uint64_t)TXT(0)->n / 16);
        if (utf8_count(TXT(0)->u.s, (size_t)TXT(0)->n) < 0) return v_tag(0);
        return v_some(in, new_text(in, TXT(0)->u.s, (size_t)TXT(0)->n));
    case B_BYTES_FROM_LIST: {
        Value r = new_bytes(in, "", 0);
        obj_reserve(in, r.u.o, TXT(0)->n + 1);
        for (int64_t i = 0; i < TXT(0)->n; i++) {
            int64_t x = TXT(0)->u.i[i];
            if (x < 0 || x > 255) bad_argument(in, "bytes.from_list needs items from 0 to 255");
            r.u.o->u.s[i] = (char)x;
        }
        r.u.o->n = TXT(0)->n;
        r.u.o->u.s[r.u.o->n] = 0;
        return r;
    }
    case B_BYTES_FROM_BASE64: {
        Buf b = {0};
        if (!base64_decode(&b, TXT(0)->u.s, (size_t)TXT(0)->n)) return buf_free(&b), v_tag(0);
        Value r = new_bytes(in, buf_str(&b), b.len);
        buf_free(&b);
        return v_some(in, r);
    }
    case B_BYTES_TO_BASE64: {
        Buf b = {0};
        base64_encode(&b, TXT(0)->u.s, (size_t)TXT(0)->n);
        Value r = new_text(in, buf_str(&b), b.len);
        buf_free(&b);
        return r;
    }
    case B_BYTES_AT:
        check_index(in, INT(1), TXT(0)->n);
        return v_int((unsigned char)TXT(0)->u.s[INT(1)]);
    case B_BYTES_SLICE:
        check_range(in, INT(1), INT(2), TXT(0)->n);
        return new_bytes(in, TXT(0)->u.s + INT(1), (size_t)(INT(2) - INT(1)));
    case B_BYTES_CONCAT: {
        Obj *x = own(in, taken(a, 0)), *y = TXT(1);
        obj_reserve(in, x, x->n + y->n + 1);
        memcpy(x->u.s + x->n, y->u.s, (size_t)y->n + 1);
        x->n += y->n;
        return v_obj(x);
    }
    case B_BYTES_INDEX_OF: {
        charge(in, (uint64_t)TXT(0)->n / 16);
        int64_t at = text_find(TXT(0), TXT(1), 0);
        return at < 0 ? v_tag(0) : v_some(in, v_int(at));
    }

    case B_LIST_LENGTH:
    case B_BYTES_LENGTH:
    case B_MAP_LENGTH: return v_int(TXT(0)->n);
    case B_LIST_AT:
        check_index(in, INT(1), TXT(0)->n);
        return incref(list_item(TXT(0), INT(1)));
    case B_LIST_GET:
        if (INT(1) < 0 || INT(1) >= TXT(0)->n) return v_tag(0);
        return v_some(in, incref(list_item(TXT(0), INT(1))));
    case B_LIST_PUSH: {
        Obj *l = own(in, taken(a, 0));
        list_push(in, l, taken(a, 1));
        return v_obj(l);
    }
    case B_LIST_SET: {
        check_index(in, INT(1), TXT(0)->n);
        Obj *l = own(in, taken(a, 0));
        decref(in, list_item(l, INT(1)));
        list_put(l, INT(1), taken(a, 2));
        return v_obj(l);
    }
    case B_LIST_SLICE: {
        check_range(in, INT(1), INT(2), TXT(0)->n);
        Value r = new_items(in, TXT(0)->kind, INT(2) - INT(1));
        if (packed(r.u.o)) {
            size_t size = item_size(r.u.o);
            if (r.u.o->n) memcpy(r.u.o->u.s, TXT(0)->u.s + (size_t)INT(1) * size, (size_t)r.u.o->n * size);
            return r;
        }
        for (int64_t i = INT(1); i < INT(2); i++) r.u.o->u.v[i - INT(1)] = incref(TXT(0)->u.v[i]);
        return r;
    }
    case B_LIST_CONCAT: {
        Obj *l = own(in, taken(a, 0));
        for (int64_t i = 0; i < TXT(1)->n; i++) list_push(in, l, incref(list_item(TXT(1), i)));
        return v_obj(l);
    }
    case B_LIST_REVERSE: {
        Obj *l = own(in, taken(a, 0));
        charge(in, (uint64_t)l->n / 4);
        for (int64_t i = 0, j = l->n - 1; i < j; i++, j--) {
            Value t = list_item(l, i);
            list_put(l, i, list_item(l, j));
            list_put(l, j, t);
        }
        return v_obj(l);
    }
    case B_LIST_CONTAINS:
        for (int64_t i = 0; i < TXT(0)->n; i++)
            if (value_equal(in, list_item(TXT(0), i), a[1])) return v_bool(true);
        return v_bool(false);
    case B_LIST_SORT_INT:
    case B_LIST_SORT_TEXT: {
        Obj *l = own(in, taken(a, 0));
        uint64_t log = 1;
        while (l->n >> log) log++;
        charge(in, (uint64_t)l->n * log / 4);
        if (l->n > 1 && e->builtin->id == B_LIST_SORT_INT) qsort(l->u.i, (size_t)l->n, sizeof *l->u.i, cmp_int);
        else if (l->n > 1) qsort(l->u.v, (size_t)l->n, sizeof *l->u.v, cmp_text);
        return v_obj(l);
    }

    case B_MAP_EMPTY: return new_map(in);
    case B_MAP_GET:
    case B_MAP_HAS: {
        MapPlace at;
        Value *entry = map_find(in, TXT(0), a[1], &at);
        if (e->builtin->id == B_MAP_HAS) return v_bool(entry != NULL);
        return entry ? v_some(in, incref(entry[1])) : v_tag(0);
    }
    case B_MAP_SET: {
        Obj *m = own(in, taken(a, 0));
        Value key = taken(a, 1), val = taken(a, 2);
        map_put(in, m, key, val);
        return v_obj(m);
    }
    case B_MAP_REMOVE: {
        MapPlace at;
        if (!map_find(in, TXT(0), a[1], &at)) return taken(a, 0);
        Obj *m = own(in, taken(a, 0));
        Value *entry = map_entry(m, at), key = entry[0], val = entry[1];
        map_cut(in, m, at);
        decref(in, key);
        decref(in, val);
        return v_obj(m);
    }
    case B_MAP_KEYS: {
        int64_t n = TXT(0)->n;
        MapPlace at = {0, 0};
        Value *key = map_next(TXT(0), &at), r = new_items(in, key && key->k == V_INT ? O_INTS : O_LIST, n);
        for (int64_t i = 0; key; key = map_next(TXT(0), &at)) list_put(r.u.o, i++, incref(*key));
        return r;
    }
    case B_OPTION_OR: return value_tag(a[0]) == 1 ? incref(variant_field(a[0], 0)) : taken(a, 1);
    case B_RESULT_IS_OK: return v_bool(value_tag(a[0]) == 0);
    case B_REGEX_MATCHES: return v_bool(pattern_matches(in, TXT(0), TXT(1)));
    case B_REGEX_FIND: {
        Value groups;
        return pattern_find(in, TXT(0), TXT(1), &groups) ? v_some(in, groups) : v_tag(0);
    }
    case B_REGEX_FIND_ALL: return pattern_find_all(in, TXT(0), TXT(1));
    case B_REGEX_REPLACE: return pattern_replace(in, TXT(0), TXT(1), TXT(2));
    case B_DATE_FORMAT: return date_text(in, INT(0));
    case B_DATE_PARSE: case B_DATE_FROM_PARTS: {
        int64_t ms;
        bool ok = e->builtin->id == B_DATE_PARSE ? date_of_text(TXT(0), &ms) : date_of_record(TXT(0), &ms);
        return ok ? v_some(in, v_int(ms)) : v_tag(0);
    }
    case B_DATE_PARTS: return date_record(in, INT(0));
    case B_DATE_WEEKDAY: return v_int(date_day(in, INT(0)));
    case B_RESULT_OR: return value_tag(a[0]) == 0 ? incref(variant_field(a[0], 0)) : taken(a, 1);

    case B_JSON_ENCODE: {
        Buf b = {0};
        json_encode(in, &b, a[0], e->args[0]->type);
        if (b.len > in->max_mem) buf_free(&b), take_mem(in, SIZE_MAX);
        Value r = new_text(in, buf_str(&b), b.len);
        buf_free(&b);
        return r;
    }
    case B_JSON_FIELD: charge(in, (uint64_t)TXT(0)->n / 16); return json_take(in, TXT(0), TXT(1));
    case B_JSON_ITEMS: charge(in, (uint64_t)TXT(0)->n / 16); return json_take(in, TXT(0), NULL);
    case B_JSON_DECODE: {
        Buf msg = {0};
        Value v;
        bool ok = json_decode(in, TXT(0)->u.s, (size_t)TXT(0)->n, e->type->a, &v, &msg);
        Value r = ok ? v_ok(in, v) : v_err(in, buf_str(&msg));
        buf_free(&msg);
        return r;
    }
    case B_FILE_NARROW_READ:
    case B_FILE_NARROW_WRITE: {
        if (!safe_folder(TXT(1)))
            raise_fault(in, "permission_denied", NULL, 0, 0,
                        "a folder must be a relative path without `.` or `..` parts");
        const char *p = TXT(0)->n ? arena_printf("%s/%s", TXT(0)->u.s, TXT(1)->u.s) : TXT(1)->u.s;
        return new_cap(in, TXT(0)->tag, p);
    }
    default: break;
    }
#undef TXT
#undef INT
#undef FLT
    raise_fault(in, "internal", NULL, 0, 0, "unknown builtin");
}

/* ---- expressions ---- */

static Value eval(Interp *in, Expr *e);

/* Room for one more call, or a fault. */
static void make_room(Interp *in) {
    guard_stack(in);
    if (in->top < in->frames_end) return;
    int depth = (int)(in->top - in->frames);
    if (depth >= in->max_depth)
        raise_fault(in, "call_depth", NULL, 0, 0, "calls are nested more than %d deep", in->max_depth);
    int cap = depth ? depth : 32;
    cap = cap > in->max_depth - cap ? in->max_depth : cap * 2;
    in->frames = xrealloc(in->frames, (size_t)cap * sizeof *in->frames);
    in->top = in->frames + depth;
    in->frames_end = in->frames + cap;
}

static inline void make_slots(Interp *in, int slots) {
    int need = in->sp + slots;
    if (need > in->stack_cap) {
        while (in->stack_cap < need) in->stack_cap = in->stack_cap ? in->stack_cap * 2 : 256;
        in->stack = xrealloc(in->stack, (size_t)in->stack_cap * sizeof *in->stack);
    }
}

static void push_frame(Interp *in, Decl *d, Expr *site) {
    make_room(in);
    make_slots(in, d->nslots);
    int end = in->sp + d->nslots;
    for (int i = in->sp; i < end; i++) in->stack[i] = v_unit();
    Frame *f = in->top++;
    f->d = d;
    f->site = site;
    f->base = in->sp;
    memset(f->measure, 0, sizeof f->measure);
    in->sp = end;
}

static void pop_frame(Interp *in) {
    int base = (--in->top)->base;
    while (in->sp > base) {
        Value v = in->stack[--in->sp];
        decref(in, v);
    }
}

static Value *slot(Interp *in, int i) { return &in->stack[in->top[-1].base + i]; }
static Module *cur_mod(Interp *in) { return in->top > in->frames ? in->top[-1].d->mod : in->root_mod; }

static void at_expr(Interp *in, Expr *e) {
    in->cur = e;
    in->cur_mod = cur_mod(in);
}

static void set_slot(Interp *in, int i, Value v) {
    if (i < 0) {
        decref(in, v);
        return;
    }
    Value old = *slot(in, i);
    *slot(in, i) = v;
    decref(in, old);
}

bool refinement_holds(Interp *in, Decl *d, Value v) {
    /* A refinement of a refinement holds only if the inner one does. */
    if (d->te->type->kind == TY_NAMED && d->te->type->decl->kind == D_REFINE &&
        !refinement_holds(in, d->te->type->decl, v))
        return false;
    push_frame(in, d, NULL);
    *slot(in, 0) = incref(v);
    bool ok = eval(in, d->e).u.i;
    pop_frame(in);
    return ok;
}

/* Evaluate a condition; when it is a false comparison, keep both sides for the report. */
static bool condition(Interp *in, Expr *e) {
    if (e->kind != E_BINARY || e->op < OP_EQ || e->op > OP_GE) return eval(in, e).u.i;
    Value a = eval(in, e->args[0]), b = eval(in, e->args[1]);
    bool r;
    switch (e->op) {
    case OP_EQ: r = value_equal(in, a, b); break;
    case OP_NE: r = !value_equal(in, a, b); break;
    case OP_LT: r = a.u.i < b.u.i; break;
    case OP_LE: r = a.u.i <= b.u.i; break;
    case OP_GT: r = a.u.i > b.u.i; break;
    default: r = a.u.i >= b.u.i; break;
    }
    if (!r) {
        in->fault.left = shown(a, e->args[0]->type);
        in->fault.right = shown(b, e->args[1]->type);
    }
    decref(in, a);
    decref(in, b);
    return r;
}

static void clear_operands(Interp *in) { in->fault.left = in->fault.right = in->fault.contract = NULL; }

static Contract *first_failing(Interp *in, Decl *d, bool ensures) {
    for (int i = 0; i < d->contracts.n; i++) {
        Contract *c = &d->contracts.v[i];
        if (c->ensures == ensures && !condition(in, c->e)) return c;
    }
    return NULL;
}

bool requires_hold(Interp *in, Decl *d, Value *args) {
    push_frame(in, d, NULL);
    for (int i = 0; i < d->params.n; i++) *slot(in, i) = incref(args[i]);
    bool ok = first_failing(in, d, false) == NULL;
    pop_frame(in);
    clear_operands(in);
    return ok;
}

static bool measure_less(const int64_t *a, const int64_t *b, int n) {
    for (int i = 0; i < n; i++)
        if (a[i] != b[i]) return a[i] < b[i];
    return false;
}

/* A recursive call must have a smaller measure than the call that makes it. */
void check_call_measure(Interp *in, Decl *d, Expr *site) {
    int64_t now[MAX_MEASURE] = {0};
    bool native = in->top[-1].base < 0;
    if (native) { /* the measure is interpreted, and looks for the arguments on the stack */
        make_slots(in, d->nslots);
        for (int i = 0; i < d->nslots; i++) in->stack[in->sp + i] = i < d->params.n ? frame_args(in, in->top - 1)[i] : v_unit();
        in->top[-1].base = in->sp;
        in->sp += d->nslots;
    }
    for (int i = 0; i < d->measure.n; i++) now[i] = eval(in, d->measure.v[i]).u.i;
    Frame *f = in->top - 1;
    if (native) {
        in->sp = f->base;
        f->base = -1;
    }
    memcpy(f->measure, now, sizeof now);
    if (f == in->frames || !site) return;
    Frame *up = f - 1;
    if (decl_origin(up->d)->group != decl_origin(d)->group || up->d->measure.n != d->measure.n) return;
    bool ok = measure_less(now, up->measure, d->measure.n);
    for (int i = 0; i < d->measure.n; i++) ok &= now[i] >= 0;
    if (!ok)
        raise_fault(in, "decreases_failed", up->d->mod, site->start, site->end,
                    "the measure of `%s` must get smaller with each recursive call, and stay at zero or more", d->name);
}

typedef enum { FLOW_NEXT, FLOW_RETURN, FLOW_BREAK, FLOW_CONTINUE } Flow;
static Flow exec_block(Interp *in, Block *b);

/* A precondition is broken by the caller, so the call is what gets reported. */
static NORETURN void requires_fault(Interp *in, Decl *d, Contract *bad, Expr *site) {
    in->fault.contract = expr_source(bad->e);
    Module *caller = in->top - in->frames > 1 ? in->top[-2].d->mod : in->root_mod;
    bool has_caller = site && caller;
    raise_fault(in, "requires_failed", has_caller ? caller : d->mod, has_caller ? site->start : bad->start,
                has_caller ? site->end : bad->end, "a precondition of `%s` does not hold", d->name);
}

static NORETURN void ensures_fault(Interp *in, Decl *d, Contract *bad, Value result) {
    in->fault.contract = expr_source(bad->e);
    raise_fault(in, "ensures_failed", d->mod, bad->start, bad->end,
                "`%s` returned %s, which breaks its postcondition", d->name, shown(result, d->te->type));
}

Value call_function(Interp *in, Decl *d, Value *args, Expr *site) {
    if (d->native) return ((NativeFn)d->native)(in, args, site);
    charge(in, 1);
    push_frame(in, d, site);
    for (int i = 0; i < d->params.n; i++) *slot(in, i) = args[i];
    Contract *bad = d->contracts.n ? first_failing(in, d, false) : NULL;
    if (bad) requires_fault(in, d, bad, site);
    if (d->measure.n) check_call_measure(in, d, site);
    if (d->foreign) {
        in->cur = site;
        in->ret = call_foreign(in, d, args);
    } else {
        exec_block(in, &d->body);
    }
    Value r = in->ret;
    in->ret = v_unit();
    if (d->contracts.n) {
        set_slot(in, d->params.n, incref(r));
        bad = first_failing(in, d, true);
        if (bad) ensures_fault(in, d, bad, r);
    }
    pop_frame(in);
    return r;
}

static Value refine(Interp *in, Expr *e, Value v) {
    if (e->kind == E_REFINE_FROM) {
        if (refinement_holds(in, e->decl, v)) return v_some(in, v);
        decref(in, v);
        return v_tag(0);
    }
    if (!refinement_holds(in, e->decl, v)) {
        in->fault.contract = expr_source(e->decl->e);
        raise_fault(in, "refinement_failed", cur_mod(in), e->start, e->end, "%s is not a valid `%s`",
                    shown(v, e->args[0]->type), e->decl->name);
    }
    return v;
}

static Value eval_aggregate(Interp *in, Expr *e) {
    Value r = new_agg(in, e->kind == E_VARIANT ? e->index : 0, e->nargs);
    for (int i = 0; i < e->nargs; i++) {
        Value v = eval(in, e->args[i]);
        r.u.o->u.v[e->order[i]] = v;
    }
    return r;
}

#define MAX_ARGS 16

Value apply_call(Interp *in, Expr *e, Value *a) {
    at_expr(in, e);
    if (e->decl) return call_function(in, e->decl, a, e);
    charge(in, 1);
    Value r = e->builtin->id == B_NET_STREAM ? collect_stream(in, e, a)
              : e->builtin->effect           ? host_effect(in, e, a)
                                             : call_pure(in, e, a);
    for (int i = 0; i < e->nargs; i++) decref(in, a[i]);
    return r;
}

static Value eval_call(Interp *in, Expr *e) {
    Value small[MAX_ARGS], *a = small;
    /* Wide calls are rare; their array is an object so that a fault frees it. */
    Value wide = v_unit();
    if (e->nargs > MAX_ARGS) {
        wide = new_list(in, e->nargs);
        a = wide.u.o->u.v;
    }
    for (int i = e->first_last; i < e->nargs; i++) a[i] = eval(in, e->args[i]);
    if (e->first_last) a[0] = eval(in, e->args[0]);
    Value r = apply_call(in, e, a);
    if (wide.k == V_OBJ) wide.u.o->n = 0; /* already consumed */
    decref(in, wide);
    return r;
}

static int64_t check_within(Interp *in, Expr *e, int64_t ms) {
    if (ms <= 0)
        raise_fault(in, "invalid_argument", cur_mod(in), e->start, e->end, "a deadline must be above zero milliseconds");
    return ms;
}

/* A deadline in milliseconds from now. */
static int64_t eval_within(Interp *in, Expr *e) {
    decref(in, eval(in, e->args[0]));
    return check_within(in, e, eval(in, e->args[1]).u.i);
}

/* Room for the arguments of n tasks. */
static Value task_arguments(Interp *in, int64_t n, int nargs) {
    if (n > INT64_MAX / 64 || (nargs && (size_t)n > in->max_mem / sizeof(Value) / (size_t)nargs)) take_mem(in, SIZE_MAX);
    return new_list(in, n * nargs);
}

/* parallel f(x) for x in xs */
static Value eval_parallel(Interp *in, Expr *e) {
    int64_t within = e->nargs == 3 ? eval_within(in, e->args[2]) : 0;
    Expr *call = e->args[0];
    Value xs = eval(in, e->args[1]);
    int64_t n = xs.u.o->n;
    Value args = task_arguments(in, n, call->nargs);
    for (int64_t i = 0; i < n; i++) {
        set_slot(in, e->index, incref(list_item(xs.u.o, i)));
        for (int j = 0; j < call->nargs; j++) {
            Value v = eval(in, call->args[j]);
            args.u.o->u.v[i * call->nargs + j] = v;
        }
    }
    decref(in, xs);
    at_expr(in, e);
    Value r = run_tasks(in, &call, true, args.u.o->u.v, NULL, n, within);
    decref(in, args);
    return r;
}

static Value concat(Interp *in, Value a, Value b) {
    Obj *x = own(in, a), *y = b.u.o;
    obj_reserve(in, x, x->n + y->n + 1);
    memcpy(x->u.s + x->n, y->u.s, (size_t)y->n + 1);
    x->n += y->n;
    x->chars += y->chars;
    decref(in, b);
    return v_obj(x);
}

static NORETURN void arithmetic_fault(Interp *in, Expr *e, Value a, Value b) {
    static const char *const sym[] = {[OP_ADD] = "+", [OP_SUB] = "-", [OP_MUL] = "*", [OP_DIV] = "/", [OP_REM] = "%"};
    if (b.u.i == 0 && (e->op == OP_DIV || e->op == OP_REM))
        raise_fault(in, "divide_by_zero", cur_mod(in), e->start, e->end, "division by zero");
    raise_fault(in, "overflow", cur_mod(in), e->start, e->end, "Int overflow in %lld %s %lld", (long long)a.u.i,
                sym[e->op], (long long)b.u.i);
}

static Value eval_binary(Interp *in, Expr *e) {
    Value a = eval(in, e->args[0]);
    if (e->op == OP_AND) return a.u.i ? eval(in, e->args[1]) : a;
    if (e->op == OP_OR) return a.u.i ? a : eval(in, e->args[1]);
    Value b = eval(in, e->args[1]);
    int64_t x = a.u.i, y = b.u.i, r = 0;
    bool ok = true;
    switch (e->op) {
    case OP_EQ:
    case OP_NE:
        if (a.k == V_INT) {
            r = x == y;
        } else {
            r = value_equal(in, a, b);
            decref(in, a);
            decref(in, b);
        }
        return v_bool(r == (e->op == OP_EQ));
    case OP_LT: return v_bool(x < y);
    case OP_LE: return v_bool(x <= y);
    case OP_GT: return v_bool(x > y);
    case OP_GE: return v_bool(x >= y);
    case OP_CONCAT:
        at_expr(in, e);
        return concat(in, a, b);
    case OP_ADD: ok = add_i64(x, y, &r); break;
    case OP_SUB: ok = sub_i64(x, y, &r); break;
    case OP_MUL: ok = mul_i64(x, y, &r); break;
    case OP_DIV:
        ok = y != 0 && !(x == INT64_MIN && y == -1);
        if (ok) r = x / y;
        break;
    case OP_REM:
        ok = y != 0;
        if (ok) r = y == -1 ? 0 : x % y;
        break;
    default: break;
    }
    if (!ok) arithmetic_fault(in, e, a, b);
    return v_int(r);
}

static Value eval(Interp *in, Expr *e) {
    switch (e->kind) {
    case E_INT: return v_int(e->ival);
    case E_FLOAT: return v_float(e->fval);
    case E_BOOL: return v_bool(e->ival);
    case E_UNIT: return v_unit();
    case E_TEXT: at_expr(in, e); return new_text(in, e->text, (size_t)e->text_len);
    case E_LOCAL: {
        Value *s = slot(in, e->index);
        if (!e->move) return incref(*s);
        Value v = *s;
        *s = v_unit();
        return v;
    }
    case E_CONST: {
        push_frame(in, e->decl, e);
        Value v = eval(in, e->decl->e);
        pop_frame(in);
        return v;
    }
    case E_LIST: {
        at_expr(in, e);
        Value r = new_items(in, e->nargs ? list_kind(e->args[0]->type) : O_LIST, e->nargs);
        for (int i = 0; i < e->nargs; i++) {
            Value v = eval(in, e->args[i]);
            list_put(r.u.o, i, v);
        }
        return r;
    }
    case E_CALL: return eval_call(in, e);
    case E_PARALLEL: return eval_parallel(in, e);
    case E_RECORD:
    case E_VARIANT: at_expr(in, e); return eval_aggregate(in, e);
    case E_REFINE:
    case E_REFINE_FROM: return refine(in, e, eval(in, e->args[0]));
    case E_FIELD: {
        Value o = eval(in, e->args[0]);
        if (e->index == -2) return o; /* `.value` of a refinement */
        Value v = incref(variant_field(o, e->index));
        decref(in, o);
        return v;
    }
    case E_BINARY: return eval_binary(in, e);
    case E_UNARY: {
        Value v = eval(in, e->args[0]);
        if (e->op == OP_NOT) return v_bool(!v.u.i);
        if (v.u.i == INT64_MIN)
            raise_fault(in, "overflow", cur_mod(in), e->start, e->end, "Int overflow in negation");
        return v_int(-v.u.i);
    }
    case E_HOLE:
        raise_fault(in, "hole_reached", cur_mod(in), e->start, e->end, "reached a hole: %s",
                    e->text ? e->text : "not written yet");
    default: break;
    }
    raise_fault(in, "internal", cur_mod(in), e->start, e->end, "unchecked expression");
}

/* ---- statements ---- */

/* Evaluate a right-hand side. Returns false if `try` met an Err, which is now in->ret. */
static bool eval_rhs(Interp *in, Expr *e, Value *out) {
    if (e->kind != E_TRY) return *out = eval(in, e), true;
    Value r = eval(in, e->args[0]);
    if (value_tag(r) == 1) return in->ret = r, false;
    *out = incref(variant_field(r, 0));
    decref(in, r);
    return true;
}

static NORETURN void invariant_fault(Interp *in, Contract *c) {
    in->fault.contract = expr_source(c->e);
    raise_fault(in, "invariant_failed", cur_mod(in), c->start, c->end, "a loop invariant does not hold");
}

static NORETURN void expect_fault(Interp *in, Stmt *s) {
    raise_fault(in, "expect_failed", cur_mod(in), s->start, s->end, "expected `%s` to be true", expr_source(s->e));
}

/* The invariants of a loop hold before each round and when the condition ends it. */
static void check_invariants(Interp *in, Stmt *s) {
    for (int i = 0; i < s->invariants.n; i++) {
        Contract *c = &s->invariants.v[i];
        if (!condition(in, c->e)) invariant_fault(in, c);
    }
}

static void exec_parallel(Interp *in, Stmt *s) {
    Block *b = &s->body;
    int64_t within = s->e ? eval_within(in, s->e) : 0;
    if (b->n == 0) return;
    int total = 0;
    Expr **calls = arena((size_t)b->n * sizeof *calls);
    int *first = arena((size_t)b->n * sizeof *first);
    for (int i = 0; i < b->n; i++) {
        calls[i] = b->v[i]->e;
        first[i] = total;
        total += calls[i]->nargs;
    }
    Value args = new_list(in, total);
    for (int i = 0; i < b->n; i++)
        for (int j = 0; j < calls[i]->nargs; j++) {
            Value v = eval(in, calls[i]->args[j]);
            args.u.o->u.v[first[i] + j] = v;
        }
    at_expr(in, calls[0]);
    Value r = run_tasks(in, calls, false, args.u.o->u.v, first, b->n, within);
    decref(in, args);
    for (int i = 0; i < b->n; i++) set_slot(in, b->v[i]->slot, incref(r.u.o->u.v[i]));
    decref(in, r);
}

bool native_is_text(Value v, const char *s, int64_t n) { return v.u.o->n == n && memcmp(v.u.o->u.s, s, (size_t)n) == 0; }

static Flow exec_for(Interp *in, Stmt *s) {
    int id = s->e->kind == E_CALL && s->e->builtin ? (int)s->e->builtin->id : -1;
    /* A range is counted, not built, and characters are taken from their text.
     * The events of a stream are taken one by one. */
    bool range = id == B_INT_RANGE, letters = id == B_TEXT_CHARS;
    size_t at = 0;
    Stream *stream = NULL;
    Value list = v_unit();
    int64_t i = 0, n = INT64_MAX;
    if (range) {
        i = eval(in, s->e->args[0]).u.i;
        n = eval(in, s->e->args[1]).u.i;
    } else if (id == B_NET_STREAM) {
        Value a[2];
        a[0] = eval(in, s->e->args[0]);
        a[1] = eval(in, s->e->args[1]);
        at_expr(in, s->e);
        stream = stream_open(in, s->e, a);
    } else {
        list = eval(in, letters ? s->e->args[0] : s->e);
        n = letters ? list.u.o->chars : list.u.o->n;
    }
    Flow f = FLOW_NEXT;
    Value item;
    for (; i < n; i++) {
        if (stream) {
            at_expr(in, s->e);
            if (!stream_next(in, stream, &item)) break;
        }
        charge(in, 1);
        check_invariants(in, s);
        set_slot(in, s->slot, stream ? item : range ? v_int(i) : letters ? next_letter(in, list.u.o, &at) : incref(list_item(list.u.o, i)));
        f = exec_block(in, &s->body);
        if (f == FLOW_BREAK || f == FLOW_RETURN) break;
    }
    if (f != FLOW_BREAK && f != FLOW_RETURN) check_invariants(in, s);
    if (stream) stream_close(in, stream);
    decref(in, list);
    return f == FLOW_RETURN ? f : FLOW_NEXT;
}

/* The measure of a while loop, before a round. */
void check_loop_measure(Interp *in, Stmt *s, const int64_t *now, int64_t *last, bool first) {
    bool ok = true;
    for (int i = 0; i < s->measure.n; i++) ok &= now[i] >= 0;
    if (!ok || (!first && !measure_less(now, last, s->measure.n)))
        raise_fault(in, "decreases_failed", cur_mod(in), s->measure.v[0]->start, s->measure.v[s->measure.n - 1]->end,
                    "the measure of a loop must get smaller with each round, and stay at zero or more");
    memcpy(last, now, (size_t)s->measure.n * sizeof *now);
}

static Flow exec(Interp *in, Stmt *s) {
    charge(in, 1);
    Value v;
    switch (s->kind) {
    case S_LET:
    case S_VAR:
        if (!s->e) return exec_block(in, &s->body);
        /* fallthrough */
    case S_SET:
        if (!eval_rhs(in, s->e, &v)) return FLOW_RETURN;
        set_slot(in, s->slot, v);
        return FLOW_NEXT;
    case S_EXPR:
        if (!eval_rhs(in, s->e, &v)) return FLOW_RETURN;
        decref(in, v);
        return FLOW_NEXT;
    case S_IF:
        if (eval(in, s->e).u.i) return exec_block(in, &s->body);
        return s->has_else ? exec_block(in, &s->els) : FLOW_NEXT;
    case S_WHILE: {
        int64_t measure[MAX_MEASURE] = {0};
        for (bool first = true;; first = false) {
            check_invariants(in, s);
            if (!eval(in, s->e).u.i) break;
            int64_t now[MAX_MEASURE] = {0};
            for (int i = 0; i < s->measure.n; i++) now[i] = eval(in, s->measure.v[i]).u.i;
            if (s->measure.n) check_loop_measure(in, s, now, measure, first);
            charge(in, 1);
            Flow f = exec_block(in, &s->body);
            if (f == FLOW_RETURN) return f;
            if (f == FLOW_BREAK) break;
        }
        return FLOW_NEXT;
    }
    case S_FOR: return exec_for(in, s);
    case S_PARALLEL: exec_parallel(in, s); return FLOW_NEXT;
    case S_MATCH: {
        v = eval(in, s->e);
        if (s->e->type->kind == TY_TEXT || s->e->type->kind == TY_INT) {
            Arm *hit = NULL;
            for (int i = 0; i < s->arms.n && !hit; i++) {
                Arm *a = s->arms.v[i];
                if (a->other || (a->is->kind == E_INT ? v.u.i == a->is->ival : native_is_text(v, a->is->text, a->is->text_len))) hit = a;
            }
            decref(in, v);
            if (!hit) raise_fault(in, "internal", cur_mod(in), s->start, s->end, "no branch matched");
            return exec_block(in, &hit->body);
        }
        int tag = value_tag(v);
        for (int i = 0; i < s->arms.n; i++) {
            Arm *a = s->arms.v[i];
            if (a->tag != tag) continue;
            for (int j = 0; j < a->nbinds; j++)
                if (a->slots[j] >= 0) set_slot(in, a->slots[j], incref(variant_field(v, j)));
            decref(in, v);
            return exec_block(in, &a->body);
        }
        raise_fault(in, "internal", cur_mod(in), s->start, s->end, "no arm matched");
    }
    case S_RETURN:
        in->ret = eval(in, s->e);
        return FLOW_RETURN;
    case S_EXPECT:
        if (!condition(in, s->e)) expect_fault(in, s);
        return FLOW_NEXT;
    case S_BREAK: return FLOW_BREAK;
    case S_CONTINUE: return FLOW_CONTINUE;
    }
    return FLOW_NEXT;
}

static Flow exec_block(Interp *in, Block *b) {
    for (int i = 0; i < b->n; i++) {
        Flow f = exec(in, b->v[i]);
        if (f != FLOW_NEXT) return f;
    }
    return FLOW_NEXT;
}

/* ---- support for compiled programs: see native.h ---- */

void native_charge(Interp *in) { charge(in, 0); }

/* A function that cannot just begin. The step for the call comes before anything
 * that can fail; if nothing does, N_BEGIN counts it. */
void native_room(Interp *in) {
    charge(in, 1);
    make_room(in);
    in->steps--;
}

/* The first n steps of a function were counted at once, and the limit may be
 * among them. The first step is the call itself, which has no frame yet. */
void native_begin(Interp *in, int n) {
    in->steps -= (uint64_t)n;
    in->top--;
    charge(in, 1);
    in->top++;
    if (n > 1) charge(in, (uint64_t)n - 1);
}

Value native_const(Interp *in, Expr *e) { return eval(in, e); }
Value native_concat(Interp *in, Expr *e, Value a, Value b) {
    at_expr(in, e);
    return concat(in, a, b);
}
Value native_refine(Interp *in, Expr *e, Value v) { return refine(in, e, v); }

/* Calls of map functions, as apply_call does them. Maps and keys are borrowed
 * here, but native_map_set consumes its arguments. */
static Value *native_lookup(Interp *in, Expr *e, Obj *m, Value key) {
    MapPlace at;
    at_expr(in, e);
    charge(in, 1);
    return map_find(in, m, key, &at);
}

bool native_map_has(Interp *in, Expr *e, Value m, Value key) {
    return native_lookup(in, e, m.u.o, key) != NULL;
}

Value native_map_get(Interp *in, Expr *e, Value m, Value key) {
    Value *entry = native_lookup(in, e, m.u.o, key);
    return entry ? v_some(in, incref(entry[1])) : v_tag(0);
}

/* The same without the option, which would be taken apart at once. It counts
 * against the limits as if it had been there. */
bool native_map_find(Interp *in, Expr *e, Value m, Value key, Value *value) {
    Value *entry = native_lookup(in, e, m.u.o, key);
    if (!entry) return false;
    take_mem(in, sizeof(Obj));
    take_mem(in, sizeof(Value));
    in->mem -= sizeof(Obj) + sizeof(Value);
    *value = incref(entry[1]);
    return true;
}

Value native_map_set(Interp *in, Expr *e, Value m, Value key, Value value) {
    at_expr(in, e);
    charge(in, 1);
    Obj *o = own(in, m);
    map_put(in, o, key, value);
    return v_obj(o);
}

int64_t native_within(Interp *in, Expr *e, int64_t ms) { return check_within(in, e, ms); }
Value native_task_arguments(Interp *in, int64_t n, int nargs) { return task_arguments(in, n, nargs); }

NORETURN void native_arithmetic(Interp *in, Expr *e, int64_t a, int64_t b) {
    if (e->op == OP_NEG)
        raise_fault(in, "overflow", cur_mod(in), e->start, e->end, "Int overflow in negation");
    arithmetic_fault(in, e, v_int(a), v_int(b));
}

NORETURN void native_index(Interp *in, Expr *e, int64_t i, int64_t n) {
    at_expr(in, e);
    check_index(in, i, n);
    raise_fault(in, "internal", NULL, 0, 0, "the index was valid");
}

NORETURN void native_hole(Interp *in, Expr *e) {
    eval(in, e);
    raise_fault(in, "internal", NULL, 0, 0, "a hole had a value");
}

/* The operands of a comparison that was false. */
static void keep_operands(Interp *in, Expr *e, Value a, Value b) {
    if (e->kind != E_BINARY || e->op < OP_EQ || e->op > OP_GE) return;
    in->fault.left = shown(a, e->args[0]->type);
    in->fault.right = shown(b, e->args[1]->type);
}

NORETURN void native_requires(Interp *in, Decl *d, int i, Expr *site, Value a, Value b) {
    keep_operands(in, d->contracts.v[i].e, a, b);
    requires_fault(in, d, &d->contracts.v[i], site);
}

NORETURN void native_ensures(Interp *in, Decl *d, int i, Value result, Value a, Value b) {
    keep_operands(in, d->contracts.v[i].e, a, b);
    ensures_fault(in, d, &d->contracts.v[i], result);
}

NORETURN void native_invariant(Interp *in, Stmt *s, int i, Value a, Value b) {
    keep_operands(in, s->invariants.v[i].e, a, b);
    invariant_fault(in, &s->invariants.v[i]);
}

NORETURN void native_expect(Interp *in, Stmt *s, Value a, Value b) {
    keep_operands(in, s->e, a, b);
    expect_fault(in, s);
}

/* ---- contracts on literal arguments ---- */

typedef struct {
    Expr *e;
    bool holds;
} StaticCall;

static void run_static(Interp *in, void *arg) {
    StaticCall *c = arg;
    Value args[MAX_ARGS];
    for (int i = 0; i < c->e->nargs; i++) args[i] = eval(in, c->e->args[i]);
    c->holds = c->e->kind == E_REFINE ? refinement_holds(in, c->e->decl, args[0])
                                      : requires_hold(in, c->e->decl, args);
}

typedef struct {
    Decl *d;
} StaticConst;

static void run_const(Interp *in, void *arg) {
    Decl *d = ((StaticConst *)arg)->d;
    push_frame(in, d, NULL);
    Value v = eval(in, d->e);
    pop_frame(in);
    decref(in, v);
}

void check_static_contracts(Program *p) {
    Interp in;
    interp_init(&in, p, NULL);
    for (int i = 0; i < p->static_calls.n; i++) {
        StaticCall c = {p->static_calls.v[i], true};
        if (c.e->nargs > MAX_ARGS) continue;
        in.max_steps = 100000;
        in.max_mem = 16u << 20;
        bool ran = interp_protect(&in, run_static, &c);
        interp_reset(&in);
        if (!ran || c.holds) continue; /* a condition that faults is left to run time */
        Buf why = {0};
        if (c.e->kind == E_REFINE) {
            fmt_expr(&why, c.e->decl->e);
        } else {
            for (int j = 0; j < c.e->decl->contracts.n; j++) {
                if (c.e->decl->contracts.v[j].ensures) continue;
                if (why.len) buf_puts(&why, " and ");
                fmt_expr(&why, c.e->decl->contracts.v[j].e);
            }
        }
        diag(p->static_mods.v[i], SEV_ERROR, "CONTRACT_VIOLATED", c.e->start, c.e->end,
             "these arguments break the condition of `%s`: %s", c.e->decl->name, buf_str(&why));
        buf_free(&why);
    }
    for (int i = 0; i < p->mods.n; i++)
        for (int j = 0; j < p->mods.v[i]->decls.n; j++) {
            StaticConst c = {p->mods.v[i]->decls.v[j]};
            if (c.d->kind != D_CONST) continue;
            in.max_steps = 1000000;
            in.max_mem = 64u << 20;
            if (!interp_protect(&in, run_const, &c) && strcmp(in.fault.kind, "hole_reached") != 0)
                diag(c.d->mod, SEV_ERROR, "BAD_CONST", c.d->e->start, c.d->e->end,
                     "the value of `%s` cannot be computed: %s", c.d->name, in.fault.message);
            interp_reset(&in);
        }
    interp_free(&in);
}
