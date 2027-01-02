/* Factory: compiling to native programs.
 *
 * Each Factory function becomes a C function with the same steps in the same
 * order. Int, Bool and Float are plain C values, everything else is a counted
 * Value. Anything rare or delicate is left to the runtime.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include "build.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "native.h"
#include "os.h"
#include "query.h"

/* The runtime library and its headers, put into this program by the Makefile. */
extern const char embedded_runtime[], embedded_runtime_end[];
extern const char embedded_headers[], embedded_headers_end[];
#ifdef _WIN32
extern const char embedded_manifest[], embedded_manifest_end[];
#endif

/* The usual defences, in case the C underneath has a mistake after all. */
#if defined(_WIN32)
#define HARDENING "-fstack-protector-strong", "-Wl,--dynamicbase,--nxcompat,--high-entropy-va",
#elif defined(__APPLE__)
#define HARDENING "-fstack-protector-strong", "-U_FORTIFY_SOURCE", "-D_FORTIFY_SOURCE=2", "-fPIE",
#else
#define HARDENING "-fstack-protector-strong", "-U_FORTIFY_SOURCE", "-D_FORTIFY_SOURCE=2", "-fPIE", "-pie", "-Wl,-z,relro,-z,now,-z,noexecstack",
#endif

typedef struct {
    Buf *b;
    Decl *d;
    int indent, temps, hidden;
    bool local;   /* steps and location are in local variables: see native.h */
    int steps;    /* how many are written down in the function */
    bool counted; /* the next one was counted with the call */
    Type **slots; /* type of each local, or NULL */
    Buf top;      /* declarations at the start of the function */
    Buf release;  /* what to let go of at its end */
} Gen;

/* Whether a line of C calls the runtime or another function, which then need the
 * steps and the location. Releasing a value needs neither. */
static bool calls_out(const char *s) {
    for (const char *p = s; (p = strstr(p, "(in, ")); p++)
        if (p - s < 6 || strncmp(p - 6, "n_drop", 6) != 0) return true;
    return false;
}

static void line(Gen *g, const char *fmt, ...) PRINTF_LIKE(2, 3);
static void line(Gen *g, const char *fmt, ...) {
    va_list ap;
    char small[512];
    va_start(ap, fmt);
    int n = vsnprintf(small, sizeof small, fmt, ap);
    va_end(ap);
    char *s = small;
    if (n >= (int)sizeof small) {
        s = xmalloc((size_t)n + 1);
        va_start(ap, fmt);
        vsnprintf(s, (size_t)n + 1, fmt, ap);
        va_end(ap);
    }
    if (s[0] == '}') g->indent--;
    bool out = g->local && calls_out(s);
    const char *fault = out && strncmp(s, "if (N_RARE(", 11) == 0 ? strstr(s, ") native_") : NULL;
    if (out && !fault) buf_indent(g->b, g->indent), buf_puts(g->b, "N_OUT(in);\n");
    buf_indent(g->b, g->indent);
    if (fault) buf_printf(g->b, "%.*s) { N_OUT(in); %s }", (int)(fault - s), s, fault + 2);
    else buf_puts(g->b, s);
    buf_putc(g->b, '\n');
    if (out && !fault) buf_indent(g->b, g->indent), buf_puts(g->b, "N_BACK(in);\n");
    if (n && s[n - 1] == '{') g->indent++;
    if (s != small) free(s);
}

#define S(...) arena_printf(__VA_ARGS__)

/* What follows belongs to this expression, should it fail. */
static void at(Gen *g, int number) {
    if (g->local) line(g, "last = %d;", number);
    else line(g, "N_AT(in, X[%d]);", number);
}

static void step(Gen *g) {
    if (g->counted) {
        g->counted = false;
        return;
    }
    g->steps++;
    if (g->local) line(g, "N_COUNT(1);");
    else line(g, "N_STEP(in, 1);");
}

/* Where a loop begins another round, and where it is over. */
static void round_begins(Gen *g) {
    if (g->local) line(g, "N_ROUND();");
}

/* ---- types ---- */

static TypeKind shape(Type *t) {
    while (t->kind == TY_NAMED && t->decl->kind == D_REFINE) t = t->decl->te->type;
    return t->kind == TY_INT || t->kind == TY_BOOL || t->kind == TY_FLOAT ? t->kind : TY_TEXT;
}
static bool counted(Type *t) { return shape(t) == TY_TEXT; }

static const char *ctype(Type *t) {
    TypeKind k = shape(t);
    return k == TY_INT ? "int64_t" : k == TY_BOOL ? "bool" : k == TY_FLOAT ? "double" : "Value";
}
static const char *box(const char *x, Type *t) {
    TypeKind k = shape(t);
    return k == TY_INT ? S("N_INT(%s)", x) : k == TY_BOOL ? S("N_BOOL(%s)", x) : k == TY_FLOAT ? S("N_FLOAT(%s)", x) : x;
}
static const char *unbox(const char *x, Type *t) {
    TypeKind k = shape(t);
    return k == TY_INT ? S("(%s).u.i", x) : k == TY_BOOL ? S("((%s).u.i != 0)", x) : k == TY_FLOAT ? S("(%s).u.f", x) : x;
}
static const char *kind_name(Type *item) {
    TypeKind k = shape(item);
    return k == TY_INT ? "O_INTS" : k == TY_FLOAT ? "O_FLOATS" : k == TY_BOOL ? "O_BOOLS" : "O_LIST";
}
/* Item i of a list, where it is. Numbers and truth values are not boxed there. */
static const char *item_of(const char *list, const char *i, Type *item) {
    TypeKind k = shape(item);
    return S("%s.u.o->u.%s[%s]", list, k == TY_INT ? "i" : k == TY_FLOAT ? "f" : k == TY_BOOL ? "b" : "v", i);
}
static const char *keep(const char *x, Type *t) { return counted(t) ? S("n_keep(%s)", x) : x; }

static Type *arm_type(Type *t, int tag, int i) {
    if (t->kind == TY_NAMED) return t->decl->variants.v[tag].fields.v[i].te->type;
    return t->kind == TY_RESULT && tag == 1 ? t->b : t->a;
}

/* ---- expressions: each returns a C expression that owns its value ---- */

static const char *gen(Gen *g, Expr *e);

static const char *temp(Gen *g, const char *type, const char *value) {
    const char *t = S("t%d", g->temps++);
    line(g, "%s %s = %s;", type, t, value);
    return t;
}

static const char *slot_name(Gen *g, int slot) {
    return slot == g->d->params.n && !g->slots[slot] ? "ret" : S("v%d", slot);
}

/* A value that can be looked at in place, without owning it; or NULL. */
static const char *borrow(Gen *g, Expr *e) {
    if (e->kind == E_LOCAL && !e->move) return slot_name(g, e->index);
    if (e->kind != E_FIELD) return NULL;
    const char *o = borrow(g, e->args[0]);
    if (!o || e->index == -2) return o;
    return unbox(S("%s.u.o->u.v[%d]", o, e->index), e->type);
}

static void drop(Gen *g, const char *x, Type *t) {
    if (counted(t)) line(g, "n_drop(in, %s);", x);
}

/* Look at an expression in place if possible. Sets *owned when it must be dropped. */
static const char *peek(Gen *g, Expr *e, bool *owned) {
    const char *b = borrow(g, e);
    *owned = !b;
    return b ? b : gen(g, e);
}

static const char *gen_compare(Gen *g, Op op, const char *a, const char *b, Type *t, bool counts) {
    bool eq = op == OP_EQ || op == OP_NE;
    if (eq && counted(t)) return temp(g, "bool", S("%svalue_equal(in, %s, %s)", op == OP_NE ? "!" : "", a, b));
    /* value_equal counts a step, and so must its replacement. */
    if (eq && (counts || shape(t) != TY_INT)) step(g);
    static const char *const sym[] = {[OP_EQ] = "==", [OP_NE] = "!=", [OP_LT] = "<", [OP_LE] = "<=", [OP_GT] = ">", [OP_GE] = ">="};
    return temp(g, "bool", S("%s %s %s", a, sym[op], b));
}

static const char *gen_binary(Gen *g, Expr *e) {
    if (e->op == OP_AND || e->op == OP_OR) {
        const char *t = temp(g, "bool", gen(g, e->args[0]));
        line(g, "if (%s%s) {", e->op == OP_AND ? "" : "!", t);
        const char *b = gen(g, e->args[1]);
        line(g, "%s = %s;", t, b);
        line(g, "}");
        return t;
    }
    if (e->op >= OP_EQ && e->op <= OP_GE) {
        bool oa, ob;
        Type *t = e->args[0]->type;
        const char *a = peek(g, e->args[0], &oa), *b = peek(g, e->args[1], &ob);
        const char *r = gen_compare(g, e->op, a, b, t, false);
        if (oa) drop(g, a, t);
        if (ob) drop(g, b, t);
        return r;
    }
    const char *a = gen(g, e->args[0]), *b = gen(g, e->args[1]);
    if (e->op == OP_CONCAT) return temp(g, "Value", S("native_concat(in, X[%d], %s, %s)", e->number, a, b));
    const char *t = S("t%d", g->temps++);
    line(g, "int64_t %s;", t);
    if (e->op == OP_DIV || e->op == OP_REM) {
        line(g, "if (N_RARE(%s == 0%s)) native_arithmetic(in, X[%d], %s, %s);", b,
             e->op == OP_DIV ? S(" || (%s == -1 && %s == INT64_MIN)", b, a) : "", e->number, a, b);
        if (e->op == OP_DIV) line(g, "%s = %s / %s;", t, a, b);
        else line(g, "%s = %s == -1 ? 0 : %s %% %s;", t, b, a, b);
    } else {
        line(g, "if (N_RARE(__builtin_%s_overflow(%s, %s, &%s))) native_arithmetic(in, X[%d], %s, %s);",
             e->op == OP_ADD ? "add" : e->op == OP_SUB ? "sub" : "mul", a, b, t, e->number, a, b);
    }
    return t;
}

static bool calls(Expr *e, int id) { return e->kind == E_CALL && e->builtin && (int)e->builtin->id == id; }

/* Neither allocates nor fails, and takes no step. */
static bool plain(Expr *e) {
    return e->kind == E_INT || e->kind == E_BOOL || e->kind == E_FLOAT || (e->kind == E_LOCAL && !counted(e->type));
}

/* Where a builtin begins: its location and its step. */
static void begin(Gen *g, Expr *e) {
    at(g, e->number);
    step(g);
}

/* list.set and list.push change a list that nobody else has, if there is room.
 * Everything else is left to the runtime. */
static const char *gen_list_change(Gen *g, Expr *e) {
    bool set = e->builtin->id == B_LIST_SET;
    const char *a[3] = {"", "", ""};
    for (int i = e->first_last; i < e->nargs; i++) a[i] = gen(g, e->args[i]);
    if (e->first_last) a[0] = gen(g, e->args[0]);
    Type *item = e->type->a;
    const char *xs = a[0], *x = a[set ? 2 : 1], *r = S("t%d", g->temps++);
    line(g, "Value %s;", r);
    line(g, "if (%s.u.o->rc == 1 && %s) {", xs,
         set ? S("(uint64_t)(%s) < (uint64_t)%s.u.o->n", a[1], xs) : S("%s.u.o->n < %s.u.o->cap", xs, xs));
    begin(g, e);
    const char *place = item_of(xs, set ? a[1] : S("%s.u.o->n++", xs), item);
    bool replaces = set && counted(item);
    if (replaces) line(g, "Value old = %s;", place);
    line(g, "%s = %s;", place, x);
    if (replaces) line(g, "n_drop(in, old);");
    line(g, "%s = %s;", r, xs);
    line(g, "}");
    line(g, "else {");
    line(g, "Value a[] = {%s, %s%s};", xs, set ? S("N_INT(%s), ", a[1]) : "", box(x, item));
    line(g, "%s = apply_call(in, X[%d], a);", r, e->number);
    line(g, "}");
    return r;
}

/* option.or and result.or, where `full` is the tag that has the value. */
static const char *gen_or(Gen *g, Expr *e, int full) {
    Expr *from = e->args[0];
    Type *t = e->type;
    const char *r = S("t%d", g->temps++);
    bool owned;
    if (calls(from, B_MAP_GET) && plain(e->args[1])) {
        bool om, ok;
        const char *m = peek(g, from->args[0], &om), *k = peek(g, from->args[1], &ok);
        line(g, "Value %s;", r);
        const char *found = temp(g, "bool", S("native_map_find(in, X[%d], %s, %s, &%s)", from->number, m, box(k, from->args[1]->type), r));
        if (om) drop(g, m, from->args[0]->type);
        if (ok) drop(g, k, from->args[1]->type);
        const char *other = gen(g, e->args[1]);
        begin(g, e);
        return temp(g, ctype(t), S("%s ? %s : %s", found, unbox(r, t), other));
    }
    const char *o = peek(g, from, &owned), *other = gen(g, e->args[1]);
    begin(g, e);
    line(g, "%s %s = %s;", ctype(t), r, other);
    line(g, "if (n_tag(%s) == %d) {", o, full);
    drop(g, r, t);
    line(g, "%s = %s;", r, keep(unbox(S("%s.u.o->u.v[0]", o), t), t));
    line(g, "}");
    if (owned) line(g, "n_drop(in, %s);", o);
    return r;
}

/* Builtins that are worth doing in place. Returns NULL for the others. */
static const char *gen_quick(Gen *g, Expr *e) {
    int id = e->builtin->id;
    bool owned;
    switch (id) {
    case B_LIST_SET: case B_LIST_PUSH: return gen_list_change(g, e);
    case B_OPTION_OR: return gen_or(g, e, 1);
    case B_RESULT_OR: return gen_or(g, e, 0);
    case B_MAP_GET: case B_MAP_HAS: {
        bool ok;
        Type *t = e->args[1]->type;
        const char *m = peek(g, e->args[0], &owned), *k = peek(g, e->args[1], &ok);
        const char *r = temp(g, ctype(e->type), S("native_map_%s(in, X[%d], %s, %s)", id == B_MAP_GET ? "get" : "has", e->number, m, box(k, t)));
        if (owned) drop(g, m, e->args[0]->type);
        if (ok) drop(g, k, t);
        return r;
    }
    case B_MAP_SET: {
        const char *a[3] = {"", "", ""};
        for (int i = e->first_last; i < 3; i++) a[i] = gen(g, e->args[i]);
        if (e->first_last) a[0] = gen(g, e->args[0]);
        return temp(g, "Value", S("native_map_set(in, X[%d], %s, %s, %s)", e->number, a[0], box(a[1], e->args[1]->type), box(a[2], e->args[2]->type)));
    }
    case B_LIST_LENGTH: case B_MAP_LENGTH: case B_BYTES_LENGTH: case B_TEXT_LENGTH: {
        const char *a = peek(g, e->args[0], &owned);
        begin(g, e);
        const char *t = temp(g, "int64_t", S("%s.u.o->%s", a, id == B_TEXT_LENGTH ? "chars" : "n"));
        if (owned) drop(g, a, e->args[0]->type);
        return t;
    }
    case B_LIST_AT: case B_BYTES_AT: {
        const char *a = peek(g, e->args[0], &owned), *i = gen(g, e->args[1]);
        begin(g, e);
        line(g, "if (N_RARE((uint64_t)(%s) >= (uint64_t)%s.u.o->n)) native_index(in, X[%d], %s, %s.u.o->n);", i, a, e->number, i, a);
        const char *t = id == B_BYTES_AT ? temp(g, "int64_t", S("(unsigned char)%s.u.o->u.s[%s]", a, i))
                                         : temp(g, ctype(e->type), keep(item_of(a, i, e->type), e->type));
        if (owned) drop(g, a, e->args[0]->type);
        return t;
    }
    case B_INT_MIN: case B_INT_MAX: {
        const char *a = gen(g, e->args[0]), *b = gen(g, e->args[1]);
        begin(g, e);
        return temp(g, "int64_t", S("%s %s %s ? %s : %s", a, id == B_INT_MIN ? "<" : ">", b, a, b));
    }
    case B_FLOAT_LESS: {
        const char *a = gen(g, e->args[0]), *b = gen(g, e->args[1]);
        begin(g, e);
        return temp(g, "bool", S("%s < %s", a, b));
    }
    case B_FLOAT_ADD: case B_FLOAT_SUB: case B_FLOAT_MUL: {
        const char *a = gen(g, e->args[0]), *b = gen(g, e->args[1]);
        const char *t = temp(g, "double", S("%s %s %s", a, id == B_FLOAT_ADD ? "+" : id == B_FLOAT_SUB ? "-" : "*", b));
        line(g, "if (N_RARE(!isfinite(%s))) {", t);
        line(g, "Value a[] = {N_FLOAT(%s), N_FLOAT(%s)};", a, b);
        line(g, "apply_call(in, X[%d], a);", e->number); /* raises the fault */
        line(g, "}");
        begin(g, e);
        return t;
    }
    default: return NULL;
    }
}

static const char *gen_call(Gen *g, Expr *e) {
    if (e->builtin) {
        const char *quick = gen_quick(g, e);
        if (quick) return quick;
    }
    const char **a = arena(((size_t)e->nargs + 1) * sizeof *a);
    for (int i = e->first_last; i < e->nargs; i++) a[i] = gen(g, e->args[i]);
    if (e->first_last) a[0] = gen(g, e->args[0]);
    Buf args = {0};
    const char *r;
    if (e->decl && !e->decl->foreign) {
        for (int i = 0; i < e->nargs; i++) buf_printf(&args, "%s, ", a[i]);
        at(g, e->number);
        r = temp(g, ctype(e->type), S("f%d(in, %sX[%d])", e->decl->number, buf_str(&args), e->number));
    } else {
        for (int i = 0; i < e->nargs; i++) buf_printf(&args, "%s%s", i ? ", " : "", box(a[i], e->args[i]->type));
        const char *arr = S("a%d", g->temps++);
        line(g, "Value %s[] = {%s};", arr, e->nargs ? buf_str(&args) : "N_UNIT");
        r = temp(g, ctype(e->type), unbox(S("apply_call(in, X[%d], %s)", e->number, arr), e->type));
    }
    buf_free(&args);
    return r;
}

/* Set a local that outlives the current C block. */
static void set_local(Gen *g, int slot, const char *x, Type *t) {
    if (slot < 0) {
        drop(g, x, t);
    } else if (!counted(t)) {
        line(g, "v%d = %s;", slot, x);
    } else {
        line(g, "{");
        line(g, "Value old = v%d;", slot);
        line(g, "v%d = %s;", slot, x);
        line(g, "n_drop(in, old);");
        line(g, "}");
    }
}

static const char *gen_within(Gen *g, Expr *e) {
    if (!e) return "0";
    const char *clock = gen(g, e->args[0]);
    line(g, "n_drop(in, %s);", clock);
    return temp(g, "int64_t", S("native_within(in, X[%d], %s)", e->number, gen(g, e->args[1])));
}

static const char *gen_parallel(Gen *g, Expr *e) {
    Expr *call = e->args[0];
    Type *item = e->args[1]->type->a;
    const char *within = gen_within(g, e->nargs == 3 ? e->args[2] : NULL), *xs = temp(g, "Value", gen(g, e->args[1]));
    int id = g->temps++;
    line(g, "int64_t n%d = %s.u.o->n;", id, xs);
    line(g, "Value a%d = native_task_arguments(in, n%d, %d);", id, id, call->nargs);
    line(g, "for (int64_t i%d = 0; i%d < n%d; i%d++) {", id, id, id, id);
    round_begins(g);
    if (e->index >= 0) set_local(g, e->index, keep(item_of(xs, S("i%d", id), item), item), item);
    for (int j = 0; j < call->nargs; j++) {
        const char *v = gen(g, call->args[j]);
        line(g, "a%d.u.o->u.v[i%d * %d + %d] = %s;", id, id, call->nargs, j, box(v, call->args[j]->type));
    }
    line(g, "}");
    round_begins(g);
    line(g, "n_drop(in, %s);", xs);
    at(g, e->number);
    const char *r = temp(g, "Value", S("run_tasks(in, &X[%d], true, a%d.u.o->u.v, NULL, n%d, %s)", call->number, id, id, within));
    line(g, "n_drop(in, a%d);", id);
    return r;
}

static const char *gen(Gen *g, Expr *e) {
    switch (e->kind) {
    case E_INT: return e->ival == INT64_MIN ? "INT64_MIN" : S("INT64_C(%lld)", (long long)e->ival);
    case E_FLOAT: return S("%a", e->fval);
    case E_BOOL: return e->ival ? "true" : "false";
    case E_UNIT: return "N_UNIT";
    case E_TEXT:
        at(g, e->number);
        return temp(g, "Value", S("new_text(in, X[%d]->text, %d)", e->number, e->text_len));
    case E_CONST: return temp(g, ctype(e->type), unbox(S("native_const(in, X[%d])", e->number), e->type));
    case E_LOCAL: {
        const char *v = slot_name(g, e->index);
        if (!counted(e->type)) return v;
        if (!e->move) return temp(g, "Value", S("n_keep(%s)", v));
        const char *t = temp(g, "Value", v);
        line(g, "%s = N_UNIT;", v);
        return t;
    }
    case E_LIST: case E_RECORD: case E_VARIANT: {
        bool list = e->kind == E_LIST;
        int tag = e->kind == E_VARIANT ? e->index : 0;
        at(g, e->number);
        const char *r = temp(g, "Value", !list ? S("new_agg(in, %d, %d)", tag, e->nargs)
                                                : S("new_items(in, %s, %d)", e->nargs ? kind_name(e->args[0]->type) : "O_LIST", e->nargs));
        for (int i = 0; i < e->nargs; i++) {
            const char *v = gen(g, e->args[i]);
            if (list) line(g, "%s = %s;", item_of(r, S("%d", i), e->args[i]->type), v);
            else line(g, "%s.u.o->u.v[%d] = %s;", r, e->order[i], box(v, e->args[i]->type));
        }
        return r;
    }
    case E_CALL: return gen_call(g, e);
    case E_PARALLEL: return gen_parallel(g, e);
    case E_REFINE: case E_REFINE_FROM: {
        const char *v = gen(g, e->args[0]);
        const char *r = S("native_refine(in, X[%d], %s)", e->number, box(v, e->args[0]->type));
        return temp(g, ctype(e->type), e->kind == E_REFINE ? unbox(r, e->type) : r);
    }
    case E_FIELD: {
        const char *b = borrow(g, e);
        if (b) return counted(e->type) ? temp(g, "Value", S("n_keep(%s)", b)) : temp(g, ctype(e->type), b);
        const char *o = gen(g, e->args[0]);
        if (e->index == -2) return o;
        const char *f = temp(g, ctype(e->type), keep(unbox(S("%s.u.o->u.v[%d]", o, e->index), e->type), e->type));
        line(g, "n_drop(in, %s);", o);
        return f;
    }
    case E_BINARY: return gen_binary(g, e);
    case E_UNARY: {
        const char *v = gen(g, e->args[0]);
        if (e->op == OP_NOT) return temp(g, "bool", S("!%s", v));
        line(g, "if (N_RARE(%s == INT64_MIN)) native_arithmetic(in, X[%d], 0, 0);", v, e->number);
        return temp(g, "int64_t", S("-%s", v));
    }
    case E_HOLE:
        line(g, "native_hole(in, X[%d]);", e->number);
        return counted(e->type) ? "N_UNIT" : "0";
    default: return "N_UNIT"; /* try and within are handled where they stand */
    }
}

/* Evaluate a condition; if it is false, run `fail`, whose two %s are the operands. */
static void gen_condition(Gen *g, Expr *e, const char *fail) {
    line(g, "{");
    if (e->kind == E_BINARY && e->op >= OP_EQ && e->op <= OP_GE) {
        bool oa, ob;
        Type *t = e->args[0]->type;
        const char *a = peek(g, e->args[0], &oa), *b = peek(g, e->args[1], &ob), *c = gen_compare(g, e->op, a, b, t, true);
        line(g, "if (N_RARE(!%s)) %s, %s, %s);", c, fail, box(a, t), box(b, t));
        if (oa) drop(g, a, t);
        if (ob) drop(g, b, t);
    } else {
        const char *c = gen(g, e);
        line(g, "if (N_RARE(!%s)) %s, N_UNIT, N_UNIT);", c, fail);
    }
    line(g, "}");
}

/* ---- statements ---- */

static void gen_block(Gen *g, Block *b);

/* A value that must be let go of however the function ends. */
static const char *hidden(Gen *g) {
    const char *h = S("h%d", g->hidden++);
    buf_printf(&g->top, "    Value %s = N_UNIT;\n", h);
    buf_printf(&g->release, "    n_drop(in, %s);\n", h);
    return h;
}

/* A right-hand side. With `try`, an Err leaves the function. */
static const char *gen_rhs(Gen *g, Expr *e) {
    if (e->kind != E_TRY) return gen(g, e);
    const char *r = temp(g, "Value", gen(g, e->args[0]));
    line(g, "if (n_tag(%s) == 1) {", r);
    line(g, "ret = %s;", r);
    line(g, "goto done;");
    line(g, "}");
    const char *v = temp(g, ctype(e->type), keep(unbox(S("%s.u.o->u.v[0]", r), e->type), e->type));
    line(g, "n_drop(in, %s);", r);
    return v;
}

static void gen_invariants(Gen *g, Stmt *s) {
    for (int i = 0; i < s->invariants.n; i++)
        gen_condition(g, s->invariants.v[i].e, S("native_invariant(in, Z[%d], %d", s->number, i));
}

static void gen_while(Gen *g, Stmt *s) {
    int id = g->temps++;
    if (s->measure.n) line(g, "int64_t last%d[%d];", id, MAX_MEASURE);
    if (s->measure.n) line(g, "bool first%d = true;", id);
    line(g, "for (;;) {");
    round_begins(g);
    gen_invariants(g, s);
    const char *c = gen(g, s->e);
    line(g, "if (!%s) break;", c);
    if (s->measure.n) {
        line(g, "int64_t now%d[%d];", id, MAX_MEASURE);
        for (int i = 0; i < s->measure.n; i++) {
            const char *m = gen(g, s->measure.v[i]);
            line(g, "now%d[%d] = %s;", id, i, m);
        }
        line(g, "check_loop_measure(in, Z[%d], now%d, last%d, first%d);", s->number, id, id, id);
        line(g, "first%d = false;", id);
    }
    step(g);
    gen_block(g, &s->body);
    line(g, "}");
    round_begins(g);
}

static void gen_for(Gen *g, Stmt *s) {
    int id = g->temps++, which = s->e->kind == E_CALL && s->e->builtin ? (int)s->e->builtin->id : -1;
    Type *item = s->e->type->a;
    const char *list = NULL, *value;
    if (which == B_NET_STREAM) {
        buf_printf(&g->top, "    Stream *s%d = NULL;\n", id);
        buf_printf(&g->release, "    if (s%d) stream_close(in, s%d);\n", id, id);
        const char *net = gen(g, s->e->args[0]), *request = gen(g, s->e->args[1]);
        line(g, "Value a%d[] = {%s, %s};", id, net, request);
        at(g, s->e->number);
        line(g, "s%d = stream_open(in, X[%d], a%d);", id, s->e->number, id);
        line(g, "for (;;) {");
        line(g, "Value e%d;", id);
        at(g, s->e->number);
        line(g, "if (!stream_next(in, s%d, &e%d)) {", id, id);
        value = S("e%d", id);
    } else if (which == B_INT_RANGE) {
        const char *from = gen(g, s->e->args[0]), *to = gen(g, s->e->args[1]);
        line(g, "int64_t n%d = %s;", id, to);
        line(g, "for (int64_t i%d = %s;; i%d++) {", id, from, id);
        round_begins(g);
        line(g, "if (i%d >= n%d) {", id, id);
        value = S("i%d", id);
    } else if (which == B_TEXT_CHARS) {
        list = hidden(g);
        const char *t = gen(g, s->e->args[0]);
        line(g, "%s = %s;", list, t);
        line(g, "size_t at%d = 0;", id);
        line(g, "for (int64_t i%d = 0;; i%d++) {", id, id);
        round_begins(g);
        line(g, "if (i%d >= %s.u.o->chars) {", id, list);
        value = S("native_letter(in, %s, &at%d)", list, id);
    } else {
        list = hidden(g);
        const char *xs = gen(g, s->e);
        line(g, "%s = %s;", list, xs);
        line(g, "for (int64_t i%d = 0;; i%d++) {", id, id);
        round_begins(g);
        line(g, "if (i%d >= %s.u.o->n) {", id, list);
        value = keep(item_of(list, S("i%d", id), item), item);
    }
    gen_invariants(g, s);
    line(g, "break;");
    line(g, "}");
    step(g);
    gen_invariants(g, s);
    if (s->slot >= 0) set_local(g, s->slot, value, item);
    else if (which == B_NET_STREAM) line(g, "n_drop(in, %s);", value);
    gen_block(g, &s->body);
    line(g, "}");
    round_begins(g);
    if (which == B_NET_STREAM) {
        line(g, "stream_close(in, s%d);", id);
        line(g, "s%d = NULL;", id);
    }
    if (list) {
        line(g, "n_drop(in, %s);", list);
        line(g, "%s = N_UNIT;", list);
    }
}

static void c_string(Buf *b, const char *s, size_t n);

static void gen_match(Gen *g, Stmt *s) {
    bool owned;
    Type *t = s->e->type;
    const char *v = peek(g, s->e, &owned);
    if (t->kind == TY_TEXT || t->kind == TY_INT) {
        /* Which branch it is, before one of them changes what was looked at. */
        int id = g->temps++;
        line(g, "int which%d = %d;", id, s->arms.n - 1);
        for (int i = 0; i < s->arms.n; i++) {
            Expr *is = s->arms.v[i]->is;
            if (!is) continue;
            Buf literal = {0};
            if (is->kind == E_TEXT) c_string(&literal, is->text, (size_t)is->text_len);
            const char *test = is->kind == E_TEXT ? S("native_is_text(%s, %s, %d)", v, buf_str(&literal), is->text_len) : S("%s == %s", v, gen(g, is));
            buf_free(&literal);
            line(g, "%sif (%s) which%d = %d;", i ? "else " : "", test, id, i);
        }
        if (owned) drop(g, v, t);
        for (int i = 0; i < s->arms.n; i++) {
            if (i + 1 < s->arms.n) line(g, "%sif (which%d == %d) {", i ? "else " : "", id, i);
            else line(g, i ? "else {" : "{");
            gen_block(g, &s->arms.v[i]->body);
            line(g, "}");
        }
        return;
    }
    /* An arm may change the variable that was looked at, but only after its
     * names are bound. */
    if (!owned) v = temp(g, "Value", v);
    const char *tag = temp(g, "int", S("n_tag(%s)", v));
    for (int i = 0; i < s->arms.n; i++) {
        Arm *a = s->arms.v[i];
        if (i + 1 < s->arms.n) line(g, "%sif (%s == %d) {", i ? "else " : "", tag, a->tag);
        else line(g, i ? "else {" : "{");
        for (int j = 0; j < a->nbinds; j++) {
            Type *bt = arm_type(t, a->tag, j);
            if (a->slots[j] >= 0) set_local(g, a->slots[j], keep(unbox(S("%s.u.o->u.v[%d]", v, j), bt), bt), bt);
        }
        if (owned) line(g, "n_drop(in, %s);", v);
        gen_block(g, &a->body);
        line(g, "}");
    }
}

static void gen_tasks(Gen *g, Stmt *s) {
    Block *b = &s->body;
    const char *within = gen_within(g, s->e);
    if (!b->n) return;
    int id = g->temps++, total = 0;
    Buf calls = {0}, first = {0};
    for (int i = 0; i < b->n; i++) {
        buf_printf(&calls, "%sX[%d]", i ? ", " : "", b->v[i]->e->number);
        buf_printf(&first, "%s%d", i ? ", " : "", total);
        total += b->v[i]->e->nargs;
    }
    line(g, "Expr *c%d[] = {%s};", id, buf_str(&calls));
    line(g, "static const int first%d[] = {%s};", id, buf_str(&first));
    line(g, "Value a%d = new_list(in, %d);", id, total);
    for (int i = 0, at = 0; i < b->n; i++)
        for (int j = 0; j < b->v[i]->e->nargs; j++) {
            Expr *x = b->v[i]->e->args[j];
            const char *v = gen(g, x);
            line(g, "a%d.u.o->u.v[%d] = %s;", id, at++, box(v, x->type));
        }
    at(g, b->v[0]->e->number);
    line(g, "Value r%d = run_tasks(in, c%d, false, a%d.u.o->u.v, first%d, %d, %s);", id, id, id, id, b->n, within);
    line(g, "n_drop(in, a%d);", id);
    for (int i = 0; i < b->n; i++) {
        Type *t = b->v[i]->te->type;
        if (b->v[i]->slot >= 0) set_local(g, b->v[i]->slot, keep(unbox(S("r%d.u.o->u.v[%d]", id, i), t), t), t);
    }
    line(g, "n_drop(in, r%d);", id);
    buf_free(&calls);
    buf_free(&first);
}

static void gen_stmt(Gen *g, Stmt *s) {
    line(g, "{");
    step(g);
    switch (s->kind) {
    case S_LET: case S_VAR: {
        if (!s->e) {
            gen_block(g, &s->body);
            break;
        }
        const char *v = gen_rhs(g, s->e);
        set_local(g, s->slot, v, s->te->type);
        break;
    }
    case S_SET: {
        const char *v = gen_rhs(g, s->e);
        set_local(g, s->slot, v, s->slot < 0 ? s->e->type : g->slots[s->slot]);
        break;
    }
    case S_EXPR: {
        const char *v = gen_rhs(g, s->e);
        line(g, counted(s->e->type) ? "n_drop(in, %s);" : "(void)%s;", v);
        break;
    }
    case S_IF: {
        const char *c = gen(g, s->e);
        line(g, "if (%s) {", c);
        gen_block(g, &s->body);
        line(g, "}");
        if (!s->has_else) break;
        line(g, "else {");
        gen_block(g, &s->els);
        line(g, "}");
        break;
    }
    case S_WHILE: gen_while(g, s); break;
    case S_FOR: gen_for(g, s); break;
    case S_MATCH: gen_match(g, s); break;
    case S_PARALLEL: gen_tasks(g, s); break;
    case S_RETURN: {
        const char *v = gen(g, s->e);
        line(g, "ret = %s;", v);
        line(g, "goto done;");
        break;
    }
    case S_EXPECT: gen_condition(g, s->e, S("native_expect(in, Z[%d]", s->number)); break;
    case S_BREAK: line(g, "break;"); break;
    case S_CONTINUE: line(g, "continue;"); break;
    }
    line(g, "}");
}

static void gen_block(Gen *g, Block *b) {
    for (int i = 0; i < b->n; i++) gen_stmt(g, b->v[i]);
}

/* ---- functions ---- */

static void expr_slots(Type **slots, Expr *e) {
    if (e->kind == E_PARALLEL && e->index >= 0) slots[e->index] = e->args[1]->type->a;
    for (int i = 0; i < e->nargs; i++) expr_slots(slots, e->args[i]);
}

static void block_slots(Type **slots, Block *b) {
    for (int i = 0; i < b->n; i++) {
        Stmt *s = b->v[i];
        if (s->e) expr_slots(slots, s->e);
        if ((s->kind == S_LET || s->kind == S_VAR) && s->slot >= 0) slots[s->slot] = s->te->type;
        if (s->kind == S_FOR && s->slot >= 0) slots[s->slot] = s->e->type->a;
        for (int j = 0; j < s->arms.n; j++) {
            Arm *a = s->arms.v[j];
            for (int k = 0; k < a->nbinds; k++)
                if (a->slots[k] >= 0) slots[a->slots[k]] = arm_type(s->e->type, a->tag, k);
            block_slots(slots, &a->body);
        }
        block_slots(slots, &s->body);
        block_slots(slots, &s->els);
    }
}

/* Loops are where it pays to keep steps and location at hand. The events of a
 * stream come from calls inside conditions, which are left as they are. */
static bool has_loop(Block *b, bool *stream) {
    bool found = false;
    for (int i = 0; i < b->n; i++) {
        Stmt *s = b->v[i];
        found |= s->kind == S_WHILE || s->kind == S_FOR;
        *stream |= s->kind == S_FOR && calls(s->e, B_NET_STREAM);
        found |= has_loop(&s->body, stream);
        found |= has_loop(&s->els, stream);
        for (int j = 0; j < s->arms.n; j++) found |= has_loop(&s->arms.v[j]->body, stream);
    }
    return found;
}

static const char *result_type(Decl *d) { return d->te ? ctype(d->te->type) : "Value"; }

static void gen_head(Buf *b, Decl *d) {
    buf_printf(b, "static %s f%d(Interp *in, ", result_type(d), d->number);
    for (int i = 0; i < d->params.n; i++) buf_printf(b, "%s v%d, ", ctype(d->params.v[i].te->type), i);
    buf_puts(b, "Expr *site)");
}

static void gen_function(Buf *out, Decl *d) {
    Buf body = {0};
    int nslots = d->nslots > d->params.n + 1 ? d->nslots : d->params.n + 1, n = d->number;
    Gen g = {.b = &body, .d = d, .indent = 1, .slots = arena((size_t)nslots * sizeof(Type *))};
    bool stream = false;
    g.local = has_loop(&d->body, &stream) && !stream;
    block_slots(g.slots, &d->body);
    for (int i = 0; i < d->params.n; i++) {
        TypeKind k = shape(d->params.v[i].te->type);
        if (k == TY_TEXT) line(&g, "args[%d] = v%d;", i, i);
        else line(&g, "args[%d].k = %s, args[%d].u.%s = v%d;", i, k == TY_INT ? "V_INT" : k == TY_BOOL ? "V_BOOL" : "V_FLOAT", i, k == TY_FLOAT ? "f" : "i", i);
    }
    bool requires = false;
    for (int i = 0; i < d->contracts.n; i++) requires |= !d->contracts.v[i].ensures;
    g.counted = d->body.n && !requires && !d->measure.n;
    buf_printf(&body, "    N_BEGIN(in, %d);\n%s", 1 + g.counted, g.local ? "    N_LOCAL(in, WRITTEN);\n" : "");
    for (int i = 0; i < d->contracts.n; i++)
        if (!d->contracts.v[i].ensures) gen_condition(&g, d->contracts.v[i].e, S("native_requires(in, D[%d], %d, site", n, i));
    if (d->measure.n) line(&g, "check_call_measure(in, D[%d], site);", n);
    gen_block(&g, &d->body);
    g.indent = 0;
    line(&g, "done:;");
    g.indent = 1;
    for (int i = 0; i < d->contracts.n; i++)
        if (d->contracts.v[i].ensures)
            gen_condition(&g, d->contracts.v[i].e, S("native_ensures(in, D[%d], %d, %s", n, i, box("ret", d->te->type)));

    buf_printf(out, "\n/* %s */\n", d->kind == D_TEST ? "a test" : d->name);
    gen_head(out, d);
    buf_puts(out, "\n{\n");
    bool plain = d->te && !counted(d->te->type);
    buf_printf(out, "    %s ret = %s;\n", result_type(d), plain ? "0" : "N_UNIT");
    for (int i = d->params.n; i < nslots; i++)
        if (g.slots[i]) buf_printf(out, "    %s v%d = %s;\n", ctype(g.slots[i]), i, counted(g.slots[i]) ? "N_UNIT" : "0");
    buf_puts(out, buf_str(&g.top));
    if (g.local) buf_printf(out, "    enum { WRITTEN = %d };\n", g.steps);
    if (d->params.n > FRAME_ARGS) buf_printf(out, "    Value args[%d];\n", d->params.n);
    buf_printf(out, "    Frame *f = n_enter(in, D[%d], site);\n", n);
    if (d->params.n > FRAME_ARGS) buf_puts(out, "    f->more = args;\n");
    else if (d->params.n) buf_puts(out, "    Value *args = f->a;\n");
    /* A measure of the innermost call is compared before it is known. */
    if (d->measure.n) buf_puts(out, "    memset(f->measure, 0, sizeof f->measure);\n");
    buf_puts(out, buf_str(&body));
    if (g.local) buf_puts(out, "    N_OUT(in);\n");
    for (int i = d->params.n; i < nslots; i++)
        if (g.slots[i] && counted(g.slots[i])) buf_printf(out, "    n_drop(in, v%d);\n", i);
    buf_puts(out, buf_str(&g.release));
    buf_puts(out, "    n_leave(in);\n");
    for (int i = 0; i < d->params.n; i++)
        if (counted(d->params.v[i].te->type)) buf_printf(out, "    n_drop(in, v%d);\n", i);
    buf_puts(out, "    return ret;\n}\n");

    /* The form that the runtime calls. */
    buf_printf(out, "static Value w%d(Interp *in, Value *a, Expr *site) {\n    ", n);
    Buf call = {0};
    buf_printf(&call, "f%d(in, ", n);
    for (int i = 0; i < d->params.n; i++) buf_printf(&call, "%s, ", unbox(S("a[%d]", i), d->params.v[i].te->type));
    buf_puts(&call, "site)");
    buf_printf(out, "%s r = %s;\n    return %s;\n}\n", result_type(d), buf_str(&call), d->te ? box("r", d->te->type) : "r");
    buf_free(&call);
    buf_free(&body);
    buf_free(&g.top);
    buf_free(&g.release);
}

static void c_string(Buf *b, const char *s, size_t n) {
    buf_putc(b, '"');
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '\n') buf_puts(b, i + 1 < n ? "\\n\"\n    \"" : "\\n");
        else if (c < 0x20 || c >= 0x7f || c == '"' || c == '\\' || c == '?') buf_printf(b, "\\%03o", c);
        else buf_putc(b, (char)c);
    }
    buf_putc(b, '"');
}

static void gen_program(Buf *out, Program *p, bool tests, int argc, char **argv) {
    NativeTables t = {0};
    char hash[65];
    native_tables(p, tests, &t);
    buf_printf(out, "/* Generated by factory " FACTORY_VERSION ". */\n#include \"factory_native.h\"\n\n"
                    "static Decl *D[%d];\nstatic Expr *X[%d];\nstatic Stmt *Z[%d];\n\n", t.decls.n + 1, t.exprs.n + 1, t.stmts.n + 1);
    for (int i = 0; i < t.decls.n; i++) {
        gen_head(out, t.decls.v[i]);
        buf_puts(out, ";\n");
    }
    for (int i = 0; i < t.decls.n; i++) gen_function(out, t.decls.v[i]);
    buf_puts(out, "\nstatic void (*const functions[])(void) = {\n");
    for (int i = 0; i < t.decls.n; i++) buf_printf(out, "    (void (*)(void))w%d,\n", i);
    buf_puts(out, "    NULL,\n};\n\nstatic const SourceFile files[] = {\n");
    int nfiles = 0;
    for (int i = 1; i < p->mods.n; i++, nfiles++) { /* after the prelude, the root comes first */
        Module *m = p->mods.v[i];
        buf_puts(out, "    {");
        c_string(out, m->path, strlen(m->path));
        buf_puts(out, ", ");
        c_string(out, m->src, (size_t)m->len);
        buf_printf(out, ", %d},\n", m->len);
    }
    buf_puts(out, "};\n\nstatic const char *const options[] = {");
    for (int i = 0; i < argc; i++) {
        c_string(out, argv[i], strlen(argv[i]));
        buf_puts(out, ", ");
    }
    program_hash(p, hash);
    buf_printf(out, "NULL};\n\nint main(int argc, char **argv) {\n"
                    "    static const NativeImage image = {files, %d, functions, %d, \"%s\", options, %d, %s, D, X, Z, %d, %d};\n"
                    "    return native_main(&image, argc, argv);\n}\n",
               nfiles, t.decls.n, hash, argc, tests ? "true" : "false", t.exprs.n, t.stmts.n);
}

/* ---- the C compiler ---- */

static bool put_file(const char *path, const char *s, size_t n) {
    FILE *f = os_create_private(path);
    if (!f) return false;
    bool ok = fwrite(s, 1, n, f) == n;
    return fclose(f) == 0 && ok;
}

static int fail_build(const char *what) {
    fprintf(stderr, "factory: %s: %s\n", what, strerror(errno));
    return 1;
}

static int compile(const char *dir, const char *output) {
#ifdef _WIN32
    const char *cc = "gcc";
#else
    const char *cc = "cc";
#endif
    const char *chosen = getenv("CC");
    if (chosen && *chosen) cc = chosen;
    const char *const argv[] = {cc, "-O2", "-std=c11", "-D_XOPEN_SOURCE=700", "-w", "-ffp-contract=off", HARDENING "-I", dir, "-o", output,
                                S("%s/program.c", dir), S("%s/runtime.a", dir),
#ifdef _WIN32
                                S("%s/manifest.o", dir), "-static", "-lm", "-lpthread", "-lbcrypt", "-lwinhttp", NULL};
#else
                                "-lm", "-lpthread", "-ldl", NULL};
#endif
    int status = os_run_attached((char *const *)argv);
    if (status == 0) return 0;
    if (status < 0 || status == 127) fprintf(stderr, "factory: cannot run the C compiler `%s`; set CC to one that works\n", cc);
    else fputs("factory: the C compiler failed\n", stderr);
    return 1;
}

int cmd_build(Program *p, const char *output, bool tests, bool emit_c, int argc, char **argv) {
    if (!output || !*output || *output == '-') {
        fputs("factory: build needs --output FILE\n", stderr);
        return 2;
    }
    Decl *entry = find_symbol(p->root, "main");
    if (!tests && (!entry || entry->kind != D_FN)) {
        fputs("factory: the file has no `main` function; --tests builds its tests\n", stderr);
        return 1;
    }
    /* Keep the options that are for the program and not for the build. */
    char **kept = arena(((size_t)argc + 1) * sizeof *kept);
    int nkept = 0;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--output") == 0) i++;
        else if (strncmp(argv[i], "--output=", 9) == 0 || strcmp(argv[i], "--tests") == 0 || strcmp(argv[i], "--emit-c") == 0) continue;
        else if (strncmp(argv[i], "--", 2) != 0) continue; /* the file */
        else {
            kept[nkept++] = argv[i];
            /* A value given as the next word goes with its option. */
            static const char *const flags[] = {"--json", "--allow-clock", "--allow-random"};
            bool flag = strchr(argv[i], '=') != NULL;
            for (int k = 0; k < 3; k++) flag |= strcmp(argv[i], flags[k]) == 0;
            if (!flag && i + 1 < argc) kept[nkept++] = argv[++i];
        }
    }
    Buf src = {0};
    gen_program(&src, p, tests, nkept, kept);
    int r = 0;
    if (emit_c) {
        if (!put_file(output, buf_str(&src), src.len)) r = fail_build(output);
        buf_free(&src);
        return r;
    }
    char *dir = os_temporary_folder();
    if (!dir) return fail_build("cannot make a temporary folder");
    const char *names[] = {S("%s/program.c", dir), S("%s/factory_native.h", dir), S("%s/runtime.a", dir), S("%s/manifest.o", dir)};
    bool ok = put_file(names[0], buf_str(&src), src.len) &&
              put_file(names[1], embedded_headers, (size_t)((uintptr_t)embedded_headers_end - (uintptr_t)embedded_headers)) &&
              put_file(names[2], embedded_runtime, (size_t)((uintptr_t)embedded_runtime_end - (uintptr_t)embedded_runtime));
#ifdef _WIN32
    ok = ok && put_file(names[3], embedded_manifest, (size_t)((uintptr_t)embedded_manifest_end - (uintptr_t)embedded_manifest));
#endif
    r = ok ? compile(dir, output) : fail_build("cannot write the temporary files");
    for (int i = 0; i < 4; i++) os_remove_file(names[i]);
    os_remove_folder(dir);
    buf_free(&src);
    return r;
}
