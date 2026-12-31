/* Factory: static proof of contracts.
 *
 * Each function is executed symbolically, path by path. Values are linear
 * expressions over unknown integers, formulas, known constructions, or opaque
 * terms. Every operation that could fault gives an obligation: a formula that
 * must follow from the facts of its path. An obligation is proved by showing
 * that the facts and its negation have no solution, by case splitting and
 * Fourier-Motzkin elimination over the integers.
 *
 * Everything here errs towards "unknown". A proof says that if the function
 * returns, it met its contract and did not fault, limits on steps, memory and
 * call depth aside. It does not say that the function returns.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include "prove.h"

#include <stdlib.h>
#include <string.h>

#include "builtins.h"
#include "query.h"

#define MAX_PATHS 200     /* per function */
#define MAX_ATOMS 64      /* unknowns in one query */
#define MAX_ROWS 200      /* inequalities during elimination */
#define MAX_BRANCHES 5000 /* case splits per obligation */
#define MAX_WORK 4000000  /* row operations per function, well under a second */
#define MAX_INLINE 4

/* ---- terms: opaque values, equal exactly when they are the same pointer ---- */

typedef struct Term {
    const char *key;
    int id;
    bool literal; /* a text literal: different literals are different values */
    struct Term *next;
} Term;

static Term *term_table[4096];
static int term_count;

static Term *term(const char *op, const int *kids, int n, const void *tag) {
    Buf b = {0};
    buf_printf(&b, "%s:%p", op, tag);
    for (int i = 0; i < n; i++) buf_printf(&b, ",%d", kids[i]);
    const char *key = intern(buf_str(&b), b.len);
    buf_free(&b);
    Term **slot = &term_table[((uintptr_t)key >> 4) % 4096];
    for (Term *t = *slot; t; t = t->next)
        if (t->key == key) return t;
    Term *t = arena(sizeof *t);
    *t = (Term){.key = key, .id = term_count++, .next = *slot};
    return *slot = t;
}

static Term *fresh(void) {
    int id = term_count;
    return term("new", &id, 1, NULL);
}

/* ---- linear expressions: c + sum of coef * term ---- */

typedef struct {
    Term *t;
    int64_t coef;
} Part;

/* Bounds such as 1 - (least Int) need more than 64 bits. */
__extension__ typedef __int128 Wide;

typedef struct {
    Wide c;
    int n;
    Part *v; /* sorted by term id, no zero coefficients */
} Lin;

#define COEF_LIMIT ((int64_t)1 << 62)

static bool fits(Wide c) { return c >= INT64_MIN && c <= INT64_MAX; }

static Lin *lin_const(Wide c) {
    Lin *l = arena(sizeof *l);
    l->c = c;
    return l;
}

static Lin *lin_term(Term *t) {
    Lin *l = lin_const(0);
    l->v = arena(sizeof *l->v);
    l->v[0] = (Part){t, 1};
    l->n = 1;
    return l;
}

/* a * ka + b * kb, or NULL if a number would grow too large. */
static Lin *lin_combine(Lin *a, int64_t ka, Lin *b, int64_t kb) {
    if (!a || !b) return NULL;
    Lin *l = lin_const(0);
    l->v = arena((size_t)(a->n + b->n + 1) * sizeof *l->v);
    int64_t x, y;
    Wide p, q;
    const Wide limit = (Wide)1 << 80;
    if (__builtin_mul_overflow(a->c, (Wide)ka, &p) || __builtin_mul_overflow(b->c, (Wide)kb, &q)) return NULL;
    if (p > limit || p < -limit || q > limit || q < -limit) return NULL;
    l->c = p + q;
    for (int i = 0, j = 0; i < a->n || j < b->n;) {
        Term *t = j >= b->n || (i < a->n && a->v[i].t->id <= b->v[j].t->id) ? a->v[i].t : b->v[j].t;
        int64_t sum = 0;
        if (i < a->n && a->v[i].t == t && (!mul_i64(a->v[i++].coef, ka, &x) || !add_i64(sum, x, &sum))) return NULL;
        if (j < b->n && b->v[j].t == t && (!mul_i64(b->v[j++].coef, kb, &y) || !add_i64(sum, y, &sum))) return NULL;
        if (sum > COEF_LIMIT || sum < -COEF_LIMIT) return NULL;
        if (sum) l->v[l->n++] = (Part){t, sum};
    }
    return l;
}

/* ---- formulas ---- */

typedef enum { F_TRUE, F_FALSE, F_LE, F_EQ, F_ATOM, F_NOT, F_AND, F_OR } FormKind;

typedef struct Form {
    FormKind k;
    Lin *lin; /* F_LE: lin <= 0; F_EQ: lin == 0 */
    Term *t;
    struct Form *a, *b;
} Form;

static Form f_true = {.k = F_TRUE}, f_false = {.k = F_FALSE};

static Form *form(FormKind k, Lin *lin, Term *t, Form *a, Form *b) {
    Form *f = arena(sizeof *f);
    *f = (Form){k, lin, t, a, b};
    return f;
}

static Form *f_bool(bool b) { return b ? &f_true : &f_false; }

static Form *f_not(Form *a) {
    if (a->k == F_TRUE) return &f_false;
    if (a->k == F_FALSE) return &f_true;
    if (a->k == F_NOT) return a->a;
    return form(F_NOT, NULL, NULL, a, NULL);
}
static Form *f_and(Form *a, Form *b) {
    if (a->k == F_FALSE || b->k == F_TRUE) return a;
    if (b->k == F_FALSE || a->k == F_TRUE) return b;
    return form(F_AND, NULL, NULL, a, b);
}
static Form *f_or(Form *a, Form *b) {
    if (a->k == F_TRUE || b->k == F_FALSE) return a;
    if (b->k == F_TRUE || a->k == F_FALSE) return b;
    return form(F_OR, NULL, NULL, a, b);
}

/* A comparison that cannot be expressed becomes an atom nothing is known about. */
static Form *f_unknown(void) { return form(F_ATOM, NULL, fresh(), NULL, NULL); }

static Form *f_le0(Lin *l) {
    if (!l) return f_unknown();
    return l->n ? form(F_LE, l, NULL, NULL, NULL) : f_bool(l->c <= 0);
}
static Form *f_le(Lin *a, Lin *b) { return f_le0(lin_combine(a, 1, b, -1)); }
static Form *f_eq0(Lin *l) {
    if (!l) return f_unknown();
    return l->n ? form(F_EQ, l, NULL, NULL, NULL) : f_bool(l->c == 0);
}
static Form *f_lin_eq(Lin *a, Lin *b) { return f_eq0(lin_combine(a, 1, b, -1)); }
static Form *f_lt(Lin *a, Lin *b) { return f_not(f_le(b, a)); }
static Form *f_iff(Form *a, Form *b) { return f_and(f_or(f_not(a), b), f_or(f_not(b), a)); }

/* ---- the solver ---- */

typedef struct {
    Wide c, v[MAX_ATOMS]; /* sum of v[i] * atom i + c <= 0 */
} Row;

typedef struct {
    Term *atoms[MAX_ATOMS];
    int natoms;
    int branches;
    bool gave_up;
} Query;

typedef struct {
    Lin **le;
    int nle;
    Term **yes, **no;
    int nyes, nno;
    Form **split; /* disjunctions not yet decided */
    int nsplit;
} Case;

/* Work done for the current function. Past the limit everything is unknown. */
static long work;

static int atom_index(Query *q, Term *t) {
    for (int i = 0; i < q->natoms; i++)
        if (q->atoms[i] == t) return i;
    if (q->natoms == MAX_ATOMS) return -1;
    q->atoms[q->natoms] = t;
    return q->natoms++;
}

/* Divide by the common factor; the constant may round towards the integers. */
static bool tighten(Row *r, int n) {
    const Wide limit = (Wide)1 << 88;
    Wide g = 0;
    for (int i = 0; i < n; i++) {
        Wide a = r->v[i] < 0 ? -r->v[i] : r->v[i], b = g;
        if (a > limit) return false;
        while (b) {
            Wide t = a % b;
            a = b;
            b = t;
        }
        g = a;
    }
    if (r->c > limit || r->c < -limit) return false;
    if (g > 1) {
        for (int i = 0; i < n; i++) r->v[i] /= g;
        r->c = r->c >= 0 ? (r->c + g - 1) / g : -(-r->c / g);
    }
    return true;
}

static bool add_row(Row *rows, int *n, Row *r, int vars) {
    work += 4 + *n / 4;
    for (int i = 0; i < *n; i++)
        if (memcmp(rows[i].v, r->v, (size_t)vars * sizeof *r->v) == 0) {
            if (r->c > rows[i].c) rows[i].c = r->c;
            return true;
        }
    if (*n == MAX_ROWS) return false;
    rows[(*n)++] = *r;
    return true;
}

/* True only if the inequalities have no integer solution. */
static bool infeasible(Query *q, Case *c) {
    if (work > MAX_WORK) return false;
    work += 50;
    Row *rows = xmalloc(MAX_ROWS * sizeof *rows), *next = xmalloc(MAX_ROWS * sizeof *next);
    int n = 0;
    bool result = false;
    for (int i = 0; i < c->nle; i++) {
        Row r = {.c = c->le[i]->c};
        bool fits = true;
        for (int j = 0; j < c->le[i]->n; j++) {
            int k = atom_index(q, c->le[i]->v[j].t);
            if (k < 0) fits = false;
            else r.v[k] = c->le[i]->v[j].coef;
        }
        /* Leaving out a fact can only make a proof harder. */
        if (!fits || !tighten(&r, MAX_ATOMS)) continue;
        if (!add_row(rows, &n, &r, MAX_ATOMS)) break;
    }
    int vars = q->natoms;
    for (;;) {
        for (int i = 0; i < n; i++) {
            bool constant = true;
            for (int j = 0; j < vars; j++) constant &= rows[i].v[j] == 0;
            if (constant && rows[i].c > 0) result = true;
        }
        if (result) break;
        /* Eliminate the variable that creates the fewest rows. */
        int best = -1;
        long cost = 0;
        for (int j = 0; j < vars; j++) {
            long pos = 0, neg = 0;
            for (int i = 0; i < n; i++) pos += rows[i].v[j] > 0, neg += rows[i].v[j] < 0;
            if (pos + neg && (best < 0 || pos * neg - pos - neg < cost)) best = j, cost = pos * neg - pos - neg;
        }
        if (best < 0) break;
        int m = 0;
        bool full = false;
        for (int i = 0; i < n && !full; i++)
            if (rows[i].v[best] == 0) full = !add_row(next, &m, &rows[i], vars);
        for (int i = 0; i < n && !full; i++) {
            if (rows[i].v[best] <= 0) continue;
            for (int j = 0; j < n && !full; j++) {
                full = work > MAX_WORK;
                if (rows[j].v[best] >= 0) continue;
                Row r = {0};
                Wide a = -rows[j].v[best], b = rows[i].v[best];
                bool ok = a < ((Wide)1 << 36) && b < ((Wide)1 << 36);
                for (int k = 0; k < vars; k++) r.v[k] = ok ? rows[i].v[k] * a + rows[j].v[k] * b : 0;
                r.c = ok ? rows[i].c * a + rows[j].c * b : 0;
                if (ok && tighten(&r, vars)) full = !add_row(next, &m, &r, vars);
            }
        }
        if (full) break;
        Row *t = rows;
        rows = next;
        next = t;
        n = m;
    }
    free(rows);
    free(next);
    return result;
}

/* Assert f (or its negation). Returns false on an immediate contradiction. */
static bool assert_form(Case *c, Form *f, bool want) {
    switch (f->k) {
    case F_TRUE: return want;
    case F_FALSE: return !want;
    case F_NOT: return assert_form(c, f->a, !want);
    case F_LE: {
        /* not (l <= 0) is 1 - l <= 0 */
        Lin *l = want ? f->lin : lin_combine(f->lin, -1, lin_const(1), 1);
        if (l) c->le[c->nle++] = l;
        return true;
    }
    case F_EQ: {
        if (!want) return c->split[c->nsplit++] = form(F_NOT, NULL, NULL, f, NULL), true;
        Lin *neg = lin_combine(f->lin, -1, lin_const(0), 0);
        c->le[c->nle++] = f->lin;
        if (neg) c->le[c->nle++] = neg;
        return true;
    }
    case F_ATOM: {
        Term **other = want ? c->no : c->yes;
        for (int i = 0, n = want ? c->nno : c->nyes; i < n; i++)
            if (other[i] == f->t) return false;
        if (want) c->yes[c->nyes++] = f->t;
        else c->no[c->nno++] = f->t;
        return true;
    }
    case F_AND:
    case F_OR:
        if ((f->k == F_AND) == want) return assert_form(c, f->a, want) && assert_form(c, f->b, want);
        c->split[c->nsplit++] = want ? f : form(F_NOT, NULL, NULL, f, NULL);
        return true;
    }
    return true;
}

static int form_size(Form *f) {
    if (!f) return 0;
    return 2 + form_size(f->a) + form_size(f->b);
}

static Case copy_case(Case *c, int room) {
    Case d = *c;
    size_t n = (size_t)room;
    d.le = xmalloc(n * sizeof *d.le);
    d.yes = xmalloc(n * sizeof *d.yes);
    d.no = xmalloc(n * sizeof *d.no);
    d.split = xmalloc(n * sizeof *d.split);
    if (c->nle) memcpy(d.le, c->le, (size_t)c->nle * sizeof *d.le);
    if (c->nyes) memcpy(d.yes, c->yes, (size_t)c->nyes * sizeof *d.yes);
    if (c->nno) memcpy(d.no, c->no, (size_t)c->nno * sizeof *d.no);
    if (c->nsplit) memcpy(d.split, c->split, (size_t)c->nsplit * sizeof *d.split);
    return d;
}

static void free_case(Case *c) {
    free(c->le);
    free(c->yes);
    free(c->no);
    free(c->split);
}

static bool refuted(Query *q, Case *c, int room);

static bool branch(Query *q, Case *c, Form *f, bool want, int room) {
    Case d = copy_case(c, room);
    bool r = !assert_form(&d, f, want) || refuted(q, &d, room);
    free_case(&d);
    return r;
}

/* Whether asserting f alone contradicts the atoms or the inequalities. */
static bool dead(Query *q, Case *c, Form *f, bool want, int room) {
    Case d = copy_case(c, room);
    bool r = !assert_form(&d, f, want) || infeasible(q, &d);
    free_case(&d);
    return r;
}

/* True only if the case has no solution. */
static bool refuted(Query *q, Case *c, int room) {
    if (q->gave_up || ++q->branches > MAX_BRANCHES || work > MAX_WORK) return q->gave_up = true, false;
    if (infeasible(q, c)) return true;
    /* Settle the splits that have one side left before guessing. */
    for (int i = 0; i < c->nsplit; i++) {
        Form *f = c->split[i], *g = f->k == F_NOT ? f->a : f;
        bool sense = f->k != F_NOT; /* true: a or b; false: not (a and b), or not (lin == 0) */
        Form *x, *y;
        if (g->k == F_EQ) {
            x = form(F_LE, lin_combine(g->lin, 1, lin_const(1), 1), NULL, NULL, NULL);
            y = form(F_LE, lin_combine(g->lin, -1, lin_const(1), 1), NULL, NULL, NULL);
            if (!x->lin || !y->lin) continue;
            sense = true;
        } else {
            x = g->a;
            y = g->b;
        }
        if (q->branches++ > MAX_BRANCHES) return q->gave_up = true, false;
        bool dx = dead(q, c, x, sense, room), dy = dead(q, c, y, sense, room);
        if (dx && dy) return true;
        if (!dx && !dy) continue;
        c->split[i] = c->split[--c->nsplit];
        if (!assert_form(c, dx ? y : x, sense)) return true;
        return refuted(q, c, room);
    }
    if (c->nsplit == 0) return false;
    Form *f = c->split[--c->nsplit], *g = f->k == F_NOT ? f->a : f;
    if (g->k == F_EQ) {
        Lin *lo = lin_combine(g->lin, 1, lin_const(1), 1), *hi = lin_combine(g->lin, -1, lin_const(1), 1);
        if (!lo || !hi) return refuted(q, c, room);
        return branch(q, c, form(F_LE, lo, NULL, NULL, NULL), true, room) &&
               branch(q, c, form(F_LE, hi, NULL, NULL, NULL), true, room);
    }
    bool sense = f->k != F_NOT;
    return branch(q, c, g->a, sense, room) && branch(q, c, g->b, sense, room);
}

/* ---- facts and relevance ---- */

typedef struct Facts {
    Form *f;
    struct Facts *next;
} Facts;

static void mark_terms(Form *f, char *seen, bool *hit, bool set) {
    if (!f) return;
    if (f->t) {
        if (seen[f->t->id]) *hit = true;
        if (set) seen[f->t->id] = 1;
    }
    for (int i = 0; f->lin && i < f->lin->n; i++) {
        if (seen[f->lin->v[i].t->id]) *hit = true;
        if (set) seen[f->lin->v[i].t->id] = 1;
    }
    mark_terms(f->a, seen, hit, set);
    mark_terms(f->b, seen, hit, set);
}

/* Whether the goal follows from the facts. */
static bool follows(Facts *facts, Form *goal) {
    if (goal->k == F_TRUE) return true;
    if (work > MAX_WORK) return false;
    VEC(Form *) all = {0}, used = {0};
    for (Facts *x = facts; x; x = x->next) {
        if (x->f->k == F_FALSE) return true;
        vec_push(all, x->f);
    }
    /* Keep the facts that share terms with the goal, directly or not. */
    char *seen = xmalloc((size_t)term_count + 1);
    memset(seen, 0, (size_t)term_count + 1);
    bool hit = false;
    mark_terms(goal, seen, &hit, true);
    /* An impossible path has facts that contradict each other, whatever the goal is. */
    bool whole = goal->k == F_FALSE;
    int room = form_size(goal) + 8;
    for (bool grew = true; grew;) {
        grew = false;
        for (int i = 0; i < all.n; i++) {
            if (!all.v[i]) continue;
            hit = whole;
            mark_terms(all.v[i], seen, &hit, false);
            if (!hit) continue;
            mark_terms(all.v[i], seen, &hit, true);
            room += form_size(all.v[i]);
            vec_push(used, all.v[i]);
            all.v[i] = NULL;
            grew = true;
        }
    }
    free(seen);
    Case empty = {0}, c = copy_case(&empty, room * 2);
    Query q = {0};
    bool r = !assert_form(&c, goal, false);
    for (int i = used.n - 1; i >= 0 && !r; i--) r = !assert_form(&c, used.v[i], true);
    if (!r) r = refuted(&q, &c, room * 2);
    free_case(&c);
    free(all.v);
    free(used.v);
    return r;
}

/* ---- symbolic values ---- */

typedef enum { S_INT, S_BOOL, S_AGG, S_TERM } SymKind;

typedef struct Sym {
    SymKind k;
    Lin *lin;
    Form *f;
    int tag, n; /* S_AGG: a record, or a variant whose tag is known */
    struct Sym **v;
    Term *t;
} Sym;

typedef struct {
    Sym **env;
    int n;
    Facts *facts;
} State;

typedef struct {
    const char *kind;
    int start, end;
    bool proved;
    const char *text;
} Obligation;

typedef struct {
    Program *p;
    Decl *d;
    VEC(Obligation) obs;
    int paths;
    bool gave_up;
    int quiet;       /* above zero, obligations belong to someone else */
    Expr *blame;     /* report obligations at this expression instead */
    int inlining;
} Prover;

static Sym *sym(SymKind k) {
    Sym *s = arena(sizeof *s);
    s->k = k;
    return s;
}
static Sym *sym_int(Lin *l) {
    Sym *s = sym(S_INT);
    s->lin = l ? l : lin_term(fresh());
    return s;
}
static Sym *sym_bool(Form *f) {
    Sym *s = sym(S_BOOL);
    s->f = f;
    return s;
}
static Sym *sym_agg(int tag, int n) {
    Sym *s = sym(S_AGG);
    s->tag = tag;
    s->n = n;
    s->v = arena(((size_t)n + 1) * sizeof *s->v);
    return s;
}

static void assume(State *s, Form *f) {
    if (f->k == F_TRUE) return;
    Facts *x = arena(sizeof *x);
    *x = (Facts){f, s->facts};
    s->facts = x;
}

static void form_key(Buf *b, Form *f) {
    if (!f) return;
    buf_printf(b, "%d", f->k);
    if (f->t) buf_printf(b, "t%d", f->t->id);
    if (f->lin) {
        buf_printf(b, "c%lld:%llu", (long long)(f->lin->c >> 64), (unsigned long long)f->lin->c);
        for (int i = 0; i < f->lin->n; i++) buf_printf(b, "+%lld*%d", (long long)f->lin->v[i].coef, f->lin->v[i].t->id);
    }
    buf_putc(b, '(');
    form_key(b, f->a);
    form_key(b, f->b);
    buf_putc(b, ')');
}

static Term *lin_as_term(Lin *l) {
    if (l->n == 1 && l->c == 0 && l->v[0].coef == 1) return l->v[0].t;
    Form f = {.k = F_LE, .lin = l};
    Buf b = {0};
    form_key(&b, &f);
    Term *t = term("lin", NULL, 0, intern(buf_str(&b), b.len));
    buf_free(&b);
    return t;
}

/* The term that stands for a value inside a larger opaque term. */
static Term *as_term(Sym *s) {
    switch (s->k) {
    case S_TERM: return s->t;
    case S_INT: return lin_as_term(s->lin);
    case S_BOOL: {
        if (s->f->k == F_ATOM) return s->f->t;
        Buf b = {0};
        form_key(&b, s->f);
        Term *t = term("bool", NULL, 0, intern(buf_str(&b), b.len));
        buf_free(&b);
        return t;
    }
    default: {
        int *kids = arena(((size_t)s->n + 1) * sizeof *kids);
        kids[0] = s->tag;
        for (int i = 0; i < s->n; i++) kids[i + 1] = as_term(s->v[i])->id;
        return term("agg", kids, s->n + 1, NULL);
    }
    }
}

static Term *sub_term(const char *op, Term *t, int a, int b) {
    int kids[] = {t->id, a, b};
    return term(op, kids, 3, NULL);
}

static Sym *eval(Prover *p, State *s, Expr *e);
static Form *eval_form(Prover *p, State *s, Expr *e) { return eval(p, s, e)->f; }

/* Evaluate a condition of a declaration in its own scope, keeping what it teaches. */
static Form *eval_in(Prover *p, State *s, Decl *d, Sym **env, Expr *e) {
    (void)d;
    State inner = {env, 0, s->facts};
    Form *f = eval_form(p, &inner, e);
    s->facts = inner.facts;
    return f;
}

/* An instance over opaque types was not checked itself, but its original was. */
static Decl *checked(Decl *d) { return d->opaque ? d->generic : d; }

static Form *refinement_form(Prover *p, State *s, Decl *d, Sym *v) {
    d = checked(d);
    Form *f = &f_true;
    Type *base = d->te->type;
    if (base->kind == TY_NAMED && base->decl->kind == D_REFINE) f = refinement_form(p, s, base->decl, v);
    Sym **env = arena(((size_t)d->nslots + 1) * sizeof *env);
    env[0] = v;
    return f_and(f, eval_in(p, s, d, env, d->e));
}

/* An unknown value of a type, named by a term, with what its type guarantees. */
static Sym *unknown(Prover *p, State *s, Type *t, Term *name, int depth) {
    Sym *r;
    switch (t->kind) {
    case TY_INT:
        r = sym_int(lin_term(name));
        assume(s, f_le(r->lin, lin_const(INT64_MAX)));
        assume(s, f_le(lin_const(INT64_MIN), r->lin));
        return r;
    case TY_BOOL: return sym_bool(form(F_ATOM, NULL, name, NULL, NULL));
    case TY_NAMED: {
        Decl *d = t->decl;
        if (d->kind == D_REFINE) {
            r = unknown(p, s, d->te->type, name, depth);
            if (depth < 4) {
                p->quiet++;
                assume(s, refinement_form(p, s, d, r));
                p->quiet--;
            }
            return r;
        }
        if (d->kind == D_RECORD && depth < 4) {
            r = sym_agg(0, d->params.n);
            for (int i = 0; i < d->params.n; i++)
                r->v[i] = unknown(p, s, d->params.v[i].te->type, sub_term("field", name, 0, i), depth + 1);
            return r;
        }
        break;
    }
    default: break;
    }
    r = sym(S_TERM);
    r->t = name;
    return r;
}

static Sym *unknown_new(Prover *p, State *s, Type *t) { return unknown(p, s, t, fresh(), 0); }

static int variant_count(Type *t) { return t->kind == TY_NAMED ? t->decl->variants.n : 2; }

/* The type of a variant's field. */
static Type *variant_type(Type *t, int tag, int i) {
    if (t->kind == TY_NAMED) return t->decl->variants.v[tag].fields.v[i].te->type;
    return t->kind == TY_RESULT && tag == 1 ? t->b : t->a;
}
static int variant_fields(Type *t, int tag) {
    if (t->kind == TY_NAMED) return t->decl->variants.v[tag].fields.n;
    return t->kind == TY_OPTION && tag == 0 ? 0 : 1;
}

/* The integer that says which variant an opaque value is. */
static Lin *tag_of(State *s, Term *t, Type *type) {
    Lin *l = lin_term(sub_term("tag", t, 0, 0));
    assume(s, f_le(lin_const(0), l));
    assume(s, f_le(l, lin_const(variant_count(type) - 1)));
    return l;
}

static Lin *length_of(State *s, Sym *v) {
    Lin *l = lin_term(sub_term("length", as_term(v), 0, 0));
    assume(s, f_le(lin_const(0), l));
    assume(s, f_le(l, lin_const(INT64_MAX)));
    return l;
}

static Form *equal(Prover *p, State *s, Sym *a, Sym *b, Type *t, int depth) {
    if (a->k == S_INT && b->k == S_INT) return f_lin_eq(a->lin, b->lin);
    if (a->k == S_BOOL && b->k == S_BOOL) return f_iff(a->f, b->f);
    if (t->kind == TY_NAMED && t->decl->kind == D_REFINE) return equal(p, s, a, b, t->decl->te->type, depth);
    if (t->kind == TY_UNIT) return &f_true;
    bool sum = t->kind == TY_OPTION || t->kind == TY_RESULT || (t->kind == TY_NAMED && t->decl->kind == D_ENUM);
    if (a->k == S_AGG && b->k == S_AGG) {
        if (a->tag != b->tag) return &f_false;
        Form *f = &f_true;
        for (int i = 0; i < a->n; i++) {
            Type *ft = sum ? variant_type(t, a->tag, i) : t->decl->params.v[i].te->type;
            f = f_and(f, equal(p, s, a->v[i], b->v[i], ft, depth + 1));
        }
        return f;
    }
    if (sum && depth < 4 && (a->k == S_AGG) != (b->k == S_AGG)) {
        Sym *known = a->k == S_AGG ? a : b, *other = a->k == S_AGG ? b : a;
        Form *f = f_lin_eq(tag_of(s, other->t, t), lin_const(known->tag));
        for (int i = 0; i < known->n; i++) {
            Type *ft = variant_type(t, known->tag, i);
            Sym *x = unknown(p, s, ft, sub_term("field", other->t, known->tag, i), depth + 1);
            f = f_and(f, equal(p, s, known->v[i], x, ft, depth + 1));
        }
        return f;
    }
    Term *x = as_term(a), *y = as_term(b);
    if (x == y) return &f_true;
    if (x->literal && y->literal) return &f_false;
    int kids[] = {x->id < y->id ? x->id : y->id, x->id < y->id ? y->id : x->id};
    return form(F_ATOM, NULL, term("eq", kids, 2, NULL), NULL, NULL);
}

/* ---- obligations ---- */

static void oblige(Prover *p, State *s, const char *kind, int start, int end, const char *text, Form *goal) {
    if (!p->quiet) {
        if (p->blame) start = p->blame->start, end = p->blame->end;
        bool ok = !p->gave_up && follows(s->facts, goal);
        Obligation *o = NULL;
        for (int i = 0; i < p->obs.n && !o; i++) {
            Obligation *x = &p->obs.v[i];
            if (x->start == start && x->end == end && strcmp(x->kind, kind) == 0 && strcmp(x->text, text) == 0) o = x;
        }
        if (o) {
            o->proved &= ok;
        } else {
            Obligation n = {kind, start, end, ok, text};
            vec_push(p->obs, n);
        }
    }
    /* Past this point the operation did not fault, so its condition held. */
    assume(s, goal);
}

static const char *source_of(Expr *e) {
    Buf b = {0};
    fmt_expr(&b, e);
    const char *r = intern(buf_str(&b), b.len);
    buf_free(&b);
    return r;
}

/* ---- expressions ---- */

static Sym *in_range(Prover *p, State *s, Expr *e, Lin *l) {
    if (!l) {
        /* Too large to represent: nothing is known, so nothing is proved. */
        oblige(p, s, "overflow", e->start, e->end, source_of(e), f_unknown());
        return unknown_new(p, s, e->type);
    }
    Form *f = f_and(f_le(l, lin_const(INT64_MAX)), f_le(lin_const(INT64_MIN), l));
    if (l->n == 0 && f->k == F_TRUE) return sym_int(l);
    oblige(p, s, "overflow", e->start, e->end, source_of(e), f);
    return sym_int(l);
}

static Lin *multiply(State *s, Lin *a, Lin *b) {
    if (!fits(a->c) || !fits(b->c)) return NULL;
    if (a->n == 0) return lin_combine(b, (int64_t)a->c, lin_const(0), 0);
    if (b->n == 0) return lin_combine(a, (int64_t)b->c, lin_const(0), 0);
    if (a->n * b->n > 9) return NULL;
    /* a * b = a * bc + (b - bc) * ac + the products of the variable parts */
    Lin *sum = lin_combine(a, (int64_t)b->c, lin_combine(b, 1, lin_const(b->c), -1), (int64_t)a->c);
    for (int i = 0; sum && i < a->n; i++)
        for (int j = 0; sum && j < b->n; j++) {
            Term *x = a->v[i].t, *y = b->v[j].t;
            int kids[] = {x->id < y->id ? x->id : y->id, x->id < y->id ? y->id : x->id};
            Lin *m = lin_term(term("product", kids, 2, NULL)), *lx = lin_term(x), *ly = lin_term(y), *zero = lin_const(0);
            Form *xp = f_le(zero, lx), *xn = f_le(lx, zero), *yp = f_le(zero, ly), *yn = f_le(ly, zero);
            if (x == y) {
                assume(s, f_le(zero, m));
            } else {
                assume(s, f_or(f_not(f_and(xp, yp)), f_le(zero, m)));
                assume(s, f_or(f_not(f_and(xn, yn)), f_le(zero, m)));
                assume(s, f_or(f_not(f_and(xp, yn)), f_le(m, zero)));
                assume(s, f_or(f_not(f_and(xn, yp)), f_le(m, zero)));
            }
            int64_t k;
            sum = mul_i64(a->v[i].coef, b->v[j].coef, &k) ? lin_combine(sum, 1, m, k) : NULL;
        }
    return sum;
}

static Sym *divide(Prover *p, State *s, Expr *e, Lin *a, Lin *b) {
    Lin *zero = lin_const(0);
    oblige(p, s, "divide_by_zero", e->start, e->end, source_of(e), f_not(f_eq0(b)));
    if (a->n == 0 && b->n == 0 && b->c != 0)
        return in_range(p, s, e, lin_const(e->op == OP_DIV ? a->c / b->c : a->c % b->c));
    int kids[] = {lin_as_term(a)->id, lin_as_term(b)->id};
    Lin *q = lin_term(term("quotient", kids, 2, NULL)), *r = lin_term(term("remainder", kids, 2, NULL));
    /* a == b * q + r, where r has the sign of a and is smaller than b */
    Lin *product = multiply(s, b, q);
    if (product) assume(s, f_lin_eq(a, lin_combine(product, 1, r, 1)));
    assume(s, f_or(f_lt(a, zero), f_le(zero, r)));
    assume(s, f_or(f_lt(zero, a), f_le(r, zero)));
    Lin *minus = lin_combine(b, -1, zero, 0);
    if (minus) {
        assume(s, f_or(f_le(b, zero), f_and(f_lt(r, b), f_lt(minus, r))));
        assume(s, f_or(f_le(zero, b), f_and(f_lt(r, minus), f_lt(b, r))));
    }
    /* The remainder is no further from zero than a. Only one quotient leaves the range of Int. */
    assume(s, f_or(f_lt(a, zero), f_le(r, a)));
    assume(s, f_or(f_lt(zero, a), f_le(a, r)));
    assume(s, f_or(f_and(f_lin_eq(a, lin_const(INT64_MIN)), f_lin_eq(b, lin_const(-1))),
                   f_and(f_le(lin_const(INT64_MIN), q), f_le(q, lin_const(INT64_MAX)))));
    /* Rounding toward zero never moves away from it. */
    assume(s, f_or(f_not(f_and(f_le(zero, a), f_le(lin_const(1), b))), f_and(f_le(zero, q), f_le(q, a))));
    if (e->op == OP_REM) return sym_int(r);
    return in_range(p, s, e, q);
}

static Sym *builtin_call(Prover *p, State *s, Expr *e, Sym **a) {
    int id = e->builtin->id, n = e->nargs;
    int *kids = arena(((size_t)n + 1) * sizeof *kids);
    for (int i = 0; i < n; i++) kids[i] = as_term(a[i])->id;
    /* The result type matters: json.decode is a different function for each. */
    Term *name = e->builtin->effect ? fresh() : term(e->builtin->sig, kids, n, e->type);
    Lin *zero = lin_const(0);
#define NEED(kind, form) oblige(p, s, kind, e->start, e->end, source_of(e), form)
#define LEN(i) length_of(s, a[i])
    switch (id) {
    case B_INT_MIN:
    case B_INT_MAX: {
        Lin *x = a[0]->lin, *y = a[1]->lin, *r = lin_term(name);
        if (x->n == 0 && y->n == 0) return sym_int((x->c < y->c) == (id == B_INT_MIN) ? x : y);
        assume(s, f_or(f_lin_eq(r, x), f_lin_eq(r, y)));
        assume(s, id == B_INT_MIN ? f_and(f_le(r, x), f_le(r, y)) : f_and(f_le(x, r), f_le(y, r)));
        return sym_int(r);
    }
    case B_INT_ABS: {
        Lin *x = a[0]->lin, *r = lin_term(name);
        NEED("overflow", f_le(lin_const(-INT64_MAX), x));
        assume(s, f_le(zero, r));
        assume(s, f_or(f_lin_eq(r, x), f_eq0(lin_combine(r, 1, x, 1))));
        return sym_int(r);
    }
    case B_LIST_LENGTH: case B_TEXT_LENGTH: case B_MAP_LENGTH: return sym_int(LEN(0));
    case B_LIST_AT:
        NEED("index_out_of_range", f_and(f_le(zero, a[1]->lin), f_lt(a[1]->lin, LEN(0))));
        break;
    case B_LIST_SET:
        NEED("index_out_of_range", f_and(f_le(zero, a[1]->lin), f_lt(a[1]->lin, LEN(0))));
        break;
    case B_LIST_SLICE: case B_TEXT_SLICE:
        NEED("index_out_of_range",
             f_and(f_and(f_le(zero, a[1]->lin), f_le(a[1]->lin, a[2]->lin)), f_le(a[2]->lin, LEN(0))));
        break;
    case B_TEXT_SPLIT:
        NEED("invalid_argument", f_lt(zero, LEN(1)));
        break;
    case B_TEXT_REPLACE:
        NEED("invalid_argument", f_lt(zero, LEN(1)));
        break;
    case B_TEXT_CODE:
        NEED("invalid_argument", f_lt(zero, LEN(0)));
        break;
    case B_FLOAT_ADD: case B_FLOAT_SUB: case B_FLOAT_MUL: case B_FLOAT_DIV:
        NEED("float_range", f_unknown());
        break;
    case B_FLOAT_SQRT: case B_FILE_NARROW_READ: case B_FILE_NARROW_WRITE:
        NEED("invalid_argument", f_unknown());
        break;
    case B_CLOCK_SLEEP_MS: NEED("invalid_argument", f_le(zero, a[1]->lin)); break;
    case B_RANDOM_INT: {
        NEED("invalid_argument", f_lt(a[1]->lin, a[2]->lin));
        Sym *r = unknown(p, s, e->type, name, 0);
        assume(s, f_and(f_le(a[1]->lin, r->lin), f_lt(r->lin, a[2]->lin)));
        return r;
    }
    case B_CONSOLE_PRINT: case B_CONSOLE_ERROR: case B_CONSOLE_READ_LINE: case B_CLOCK_NOW_MS: break;
    default:
        /* Paths, names and requests may reach beyond a grant. */
        if (e->builtin->effect) NEED("permission_denied", f_unknown());
    }
    Sym *r = unknown(p, s, e->type, name, 0);
    Lin *len = NULL;
    switch (id) {
    case B_LIST_PUSH: len = lin_combine(LEN(0), 1, lin_const(1), 1); break;
    case B_LIST_SET: case B_LIST_REVERSE: case B_LIST_SORT_INT: case B_LIST_SORT_TEXT:
    case B_TEXT_LOWER: case B_TEXT_UPPER: case B_TEXT_CHARS: case B_MAP_KEYS:
        len = LEN(0);
        break;
    case B_LIST_CONCAT: len = lin_combine(LEN(0), 1, LEN(1), 1); break;
    case B_LIST_SLICE: case B_TEXT_SLICE: len = lin_combine(a[2]->lin, 1, a[1]->lin, -1); break;
    case B_MAP_EMPTY: len = zero; break;
    case B_TEXT_SHA256: len = lin_const(64); break;
    case B_INT_RANGE: {
        Lin *diff = lin_combine(a[1]->lin, 1, a[0]->lin, -1), *l = length_of(s, r);
        assume(s, f_or(f_lin_eq(l, zero), f_lin_eq(l, diff)));
        if (diff) assume(s, f_and(f_or(f_lt(zero, l), f_le(diff, zero)), f_le(diff, l)));
        break;
    }
    case B_TEXT_COMPARE: assume(s, f_and(f_le(lin_const(-1), r->lin), f_le(r->lin, lin_const(1)))); break;
    default: break;
    }
    if (len) assume(s, f_lin_eq(length_of(s, r), len));
#undef NEED
#undef LEN
    return r;
}

static bool pure(Decl *d) {
    for (int i = 0; i < d->params.n; i++)
        if (d->params.v[i].te->type->kind == TY_CAP) return false;
    return true;
}

static Sym *function_call(Prover *p, State *s, Expr *e, Sym **a) {
    Decl *d = e->decl;
    int size = d->params.n + 1 > d->nslots ? d->params.n + 1 : d->nslots;
    Sym **env = arena((size_t)size * sizeof *env);
    for (int i = 0; i < d->params.n; i++) env[i] = a[i];
    Contracts *ks = &checked(d)->contracts;
    Expr *outer = p->blame;
    if (!outer) p->blame = e;
    for (int i = 0; i < ks->n; i++) {
        if (ks->v[i].ensures) continue;
        Form *f = eval_in(p, s, d, env, ks->v[i].e);
        oblige(p, s, "requires_failed", e->start, e->end, source_of(ks->v[i].e), f);
    }
    p->blame = outer;
    /* See through small functions, such as predicates used in contracts. */
    Block *body = &checked(d)->body;
    Stmt *only = body->n == 1 ? body->v[0] : NULL;
    if (only && only->kind == S_RETURN && p->inlining < MAX_INLINE && pure(d)) {
        State inner = {env, 0, s->facts};
        p->quiet++;
        p->inlining++;
        Sym *r = eval(p, &inner, only->e);
        p->inlining--;
        p->quiet--;
        s->facts = inner.facts;
        return r;
    }
    int *kids = arena(((size_t)d->params.n + 1) * sizeof *kids);
    for (int i = 0; i < d->params.n; i++) kids[i] = as_term(a[i])->id;
    Sym *r = unknown(p, s, e->type, pure(d) ? term("call", kids, d->params.n, d) : fresh(), 0);
    env[d->params.n] = r;
    /* A call that returns has met its postconditions, because they are checked. */
    if (p->inlining < MAX_INLINE) {
        p->quiet++;
        p->inlining++;
        for (int i = 0; i < ks->n; i++)
            if (ks->v[i].ensures) assume(s, eval_in(p, s, d, env, ks->v[i].e));
        p->inlining--;
        p->quiet--;
    }
    return r;
}

/* What was learned while evaluating the right side holds only if it ran. */
static Form *guarded(Prover *p, State *s, Expr *e, Form *guard) {
    Facts *before = s->facts;
    assume(s, guard);
    Facts *base = s->facts;
    Form *f = eval_form(p, s, e);
    Facts *learned = s->facts;
    s->facts = before;
    for (; learned != base; learned = learned->next) assume(s, f_or(f_not(guard), learned->f));
    return f;
}

static Sym *binary(Prover *p, State *s, Expr *e) {
    if (e->op == OP_AND || e->op == OP_OR) {
        Form *a = eval_form(p, s, e->args[0]);
        Form *b = guarded(p, s, e->args[1], e->op == OP_AND ? a : f_not(a));
        return sym_bool(e->op == OP_AND ? f_and(a, b) : f_or(a, b));
    }
    Sym *a = eval(p, s, e->args[0]), *b = eval(p, s, e->args[1]);
    switch (e->op) {
    case OP_EQ: return sym_bool(equal(p, s, a, b, e->args[0]->type, 0));
    case OP_NE: return sym_bool(f_not(equal(p, s, a, b, e->args[0]->type, 0)));
    case OP_LT: return sym_bool(f_lt(a->lin, b->lin));
    case OP_LE: return sym_bool(f_le(a->lin, b->lin));
    case OP_GT: return sym_bool(f_lt(b->lin, a->lin));
    case OP_GE: return sym_bool(f_le(b->lin, a->lin));
    case OP_ADD: return in_range(p, s, e, lin_combine(a->lin, 1, b->lin, 1));
    case OP_SUB: return in_range(p, s, e, lin_combine(a->lin, 1, b->lin, -1));
    case OP_MUL: return in_range(p, s, e, multiply(s, a->lin, b->lin));
    case OP_DIV: case OP_REM: return divide(p, s, e, a->lin, b->lin);
    default: {
        int kids[] = {as_term(a)->id, as_term(b)->id};
        Sym *r = unknown(p, s, e->type, term("concat", kids, 2, NULL), 0);
        assume(s, f_lin_eq(length_of(s, r), lin_combine(length_of(s, a), 1, length_of(s, b), 1)));
        return r;
    }
    }
}

static Sym *eval(Prover *p, State *s, Expr *e) {
    switch (e->kind) {
    case E_INT: return sym_int(lin_const(e->ival));
    case E_BOOL: return sym_bool(f_bool(e->ival));
    case E_UNIT: return sym_agg(0, 0);
    case E_LOCAL: return s->env[e->index];
    case E_CONST: {
        Sym *none[1] = {0};
        State inner = {none, 0, s->facts};
        p->quiet++;
        Sym *r = eval(p, &inner, e->decl->e);
        p->quiet--;
        s->facts = inner.facts;
        return r;
    }
    case E_TEXT: {
        Term *t = term("text", &e->text_len, 1, intern(e->text, (size_t)e->text_len));
        t->literal = true;
        Sym *r = sym(S_TERM);
        r->t = t;
        assume(s, f_lin_eq(length_of(s, r), lin_const(utf8_count(e->text, (size_t)e->text_len))));
        return r;
    }
    case E_LIST: {
        int *kids = arena(((size_t)e->nargs + 1) * sizeof *kids);
        for (int i = 0; i < e->nargs; i++) kids[i] = as_term(eval(p, s, e->args[i]))->id;
        Sym *r = sym(S_TERM);
        r->t = term("list", kids, e->nargs, e->type);
        assume(s, f_lin_eq(length_of(s, r), lin_const(e->nargs)));
        return r;
    }
    case E_RECORD:
    case E_VARIANT: {
        Sym *r = sym_agg(e->kind == E_VARIANT ? e->index : 0, e->nargs);
        /* Some, None, Ok and Err have no field labels to reorder. */
        for (int i = 0; i < e->nargs; i++) r->v[e->order[i]] = eval(p, s, e->args[i]);
        return r;
    }
    case E_REFINE: {
        Sym *v = eval(p, s, e->args[0]);
        Expr *outer = p->blame;
        if (!outer) p->blame = e;
        Form *f = refinement_form(p, s, e->decl, v);
        oblige(p, s, "refinement_failed", e->start, e->end, source_of(checked(e->decl)->e), f);
        p->blame = outer;
        return v;
    }
    case E_REFINE_FROM: {
        Sym *v = eval(p, s, e->args[0]), *r = sym(S_TERM);
        int id = as_term(v)->id;
        r->t = term("from", &id, 1, e->decl);
        Lin *tag = tag_of(s, r->t, e->type);
        Expr *outer = p->blame;
        if (!outer) p->blame = e;
        Form *f = refinement_form(p, s, e->decl, v);
        p->blame = outer;
        assume(s, f_iff(f_lin_eq(tag, lin_const(1)), f));
        Type *base = checked(e->decl)->te->type;
        Sym *inner = unknown(p, s, base, sub_term("field", r->t, 1, 0), 1);
        assume(s, f_or(f_not(f), equal(p, s, inner, v, base, 1)));
        return r;
    }
    case E_FIELD: {
        Sym *o = eval(p, s, e->args[0]);
        if (e->index == -2) return o;
        if (o->k == S_AGG) return o->v[e->index];
        return unknown(p, s, e->type, sub_term("field", as_term(o), 0, e->index), 0);
    }
    case E_CALL: {
        Sym **a = arena(((size_t)e->nargs + 1) * sizeof *a);
        for (int i = 0; i < e->nargs; i++) a[i] = eval(p, s, e->args[i]);
        return e->decl ? function_call(p, s, e, a) : builtin_call(p, s, e, a);
    }
    case E_PARALLEL: {
        Sym *xs = eval(p, s, e->args[1]);
        Facts *before = s->facts;
        if (e->index >= 0) s->env[e->index] = unknown_new(p, s, e->args[1]->type->a);
        eval(p, s, e->args[0]); /* for its obligations, which hold for any item */
        s->facts = before;
        Sym *r = unknown_new(p, s, e->type);
        assume(s, f_lin_eq(length_of(s, r), length_of(s, xs)));
        return r;
    }
    case E_BINARY: return binary(p, s, e);
    case E_UNARY: {
        Sym *v = eval(p, s, e->args[0]);
        if (e->op == OP_NOT) return sym_bool(f_not(v->f));
        return in_range(p, s, e, lin_combine(v->lin, -1, lin_const(0), 0));
    }
    case E_HOLE:
        oblige(p, s, "hole_reached", e->start, e->end, "", &f_false);
        return unknown_new(p, s, e->type);
    default: return unknown_new(p, s, e->type);
    }
}

/* ---- statements: every way through, as a list of outcomes ---- */

typedef enum { W_NEXT, W_RETURN, W_BREAK, W_CONTINUE } Way;

typedef struct {
    State s;
    Way way;
    Sym *ret;
} Outcome;

typedef VEC(Outcome) Outcomes;

static State fork_state(State *s) {
    State c = *s;
    c.env = arena(((size_t)s->n + 1) * sizeof *c.env);
    memcpy(c.env, s->env, (size_t)s->n * sizeof *c.env);
    return c;
}

static void add_outcome(Prover *p, Outcomes *out, State s, Way way, Sym *ret) {
    Outcome o = {s, way, ret};
    if (++p->paths > MAX_PATHS * 10 || work > MAX_WORK) p->gave_up = true;
    vec_push(*out, o);
}

static void run_block(Prover *p, State s, Block *b, Outcomes *out);

static void havoc(Prover *p, State *s, Block *b) {
    for (int i = 0; i < b->n; i++) {
        Stmt *x = b->v[i];
        if (x->kind == S_SET && x->slot >= 0) s->env[x->slot] = unknown_new(p, s, x->e->type);
        havoc(p, s, &x->body);
        havoc(p, s, &x->els);
        for (int j = 0; j < x->arms.n; j++) havoc(p, s, &x->arms.v[j]->body);
    }
}

static void invariants(Prover *p, State *s, Stmt *x, bool check) {
    for (int i = 0; i < x->invariants.n; i++) {
        Contract *c = &x->invariants.v[i];
        if (!check) p->quiet++;
        Form *f = eval_form(p, s, c->e);
        if (!check) p->quiet--;
        if (check) oblige(p, s, "invariant_failed", c->start, c->end, source_of(c->e), f);
        else assume(s, f);
    }
}

static void run_loop(Prover *p, State s, Stmt *x, Outcomes *out) {
    bool range = x->kind == S_FOR && x->e->kind == E_CALL && x->e->builtin && x->e->builtin->id == B_INT_RANGE;
    Sym *from = NULL, *to = NULL;
    if (range) {
        from = eval(p, &s, x->e->args[0]);
        to = eval(p, &s, x->e->args[1]);
    } else if (x->kind == S_FOR) {
        eval(p, &s, x->e);
    }
    invariants(p, &s, x, true);
    /* An arbitrary round: whatever the body changes is unknown, but for the invariants. */
    havoc(p, &s, &x->body);
    invariants(p, &s, x, false);
    State round = fork_state(&s), after = fork_state(&s);
    if (x->kind == S_WHILE) {
        Form *c = eval_form(p, &round, x->e);
        after.facts = round.facts;
        assume(&round, c);
        assume(&after, f_not(c));
    } else {
        Sym *item = unknown_new(p, &round, x->e->type->a);
        if (range) assume(&round, f_and(f_le(from->lin, item->lin), f_lt(item->lin, to->lin)));
        if (x->slot >= 0) round.env[x->slot] = item;
    }
    if (!follows(after.facts, &f_false)) add_outcome(p, out, after, W_NEXT, NULL);
    Outcomes body = {0};
    run_block(p, round, &x->body, &body);
    for (int i = 0; i < body.n; i++) {
        Outcome *o = &body.v[i];
        if (o->way == W_RETURN) add_outcome(p, out, o->s, W_RETURN, o->ret);
        else if (o->way == W_BREAK) add_outcome(p, out, o->s, W_NEXT, NULL);
        else invariants(p, &o->s, x, true);
    }
    free(body.v);
}

/* The right-hand side of a binding. With `try`, also returns early on Err. */
static Sym *run_rhs(Prover *p, State *s, Expr *e, Outcomes *out) {
    if (e->kind != E_TRY) return eval(p, s, e);
    Sym *r = eval(p, s, e->args[0]);
    Type *t = e->args[0]->type;
    if (r->k == S_AGG) {
        if (r->tag == 0) return r->v[0];
        add_outcome(p, out, *s, W_RETURN, r);
        return NULL;
    }
    State bad = fork_state(s);
    Lin *tag = tag_of(s, r->t, t);
    bad.facts = s->facts;
    assume(&bad, f_lin_eq(tag, lin_const(1)));
    Sym *err = sym_agg(1, 1);
    err->v[0] = unknown(p, &bad, t->b, sub_term("field", r->t, 1, 0), 1);
    add_outcome(p, out, bad, W_RETURN, err);
    assume(s, f_lin_eq(tag, lin_const(0)));
    return unknown(p, s, t->a, sub_term("field", r->t, 0, 0), 1);
}

static void run_match(Prover *p, State s, Stmt *x, Outcomes *out) {
    Sym *v = eval(p, &s, x->e);
    Type *t = x->e->type;
    Lin *tag = v->k == S_TERM ? tag_of(&s, v->t, t) : NULL;
    for (int i = 0; i < x->arms.n; i++) {
        Arm *a = x->arms.v[i];
        if (!tag && v->tag != a->tag) continue;
        State arm = fork_state(&s);
        if (tag) assume(&arm, f_lin_eq(tag, lin_const(a->tag)));
        if (follows(arm.facts, &f_false)) continue;
        for (int j = 0; j < a->nbinds && j < variant_fields(t, a->tag); j++) {
            if (a->slots[j] < 0) continue;
            arm.env[a->slots[j]] =
                tag ? unknown(p, &arm, variant_type(t, a->tag, j), sub_term("field", v->t, a->tag, j), 1) : v->v[j];
        }
        run_block(p, arm, &a->body, out);
    }
}

static void run_stmt(Prover *p, State s, Stmt *x, Outcomes *out) {
    switch (x->kind) {
    case S_LET: case S_VAR: case S_SET: {
        Sym *v = run_rhs(p, &s, x->e, out);
        if (!v) return;
        if (x->slot >= 0) s.env[x->slot] = v;
        break;
    }
    case S_EXPR:
        if (!run_rhs(p, &s, x->e, out)) return;
        break;
    case S_PARALLEL:
        for (int i = 0; i < x->body.n; i++) {
            Sym *v = eval(p, &s, x->body.v[i]->e);
            if (x->body.v[i]->slot >= 0) s.env[x->body.v[i]->slot] = v;
        }
        break;
    case S_IF: {
        Form *c = eval_form(p, &s, x->e);
        State yes = fork_state(&s), no = fork_state(&s);
        assume(&yes, c);
        assume(&no, f_not(c));
        /* Leaving out impossible paths keeps their number down. */
        if (!follows(yes.facts, &f_false)) run_block(p, yes, &x->body, out);
        if (!follows(no.facts, &f_false)) run_block(p, no, &x->els, out);
        return;
    }
    case S_WHILE: case S_FOR: run_loop(p, s, x, out); return;
    case S_MATCH: run_match(p, s, x, out); return;
    case S_RETURN: {
        Sym *r = eval(p, &s, x->e);
        add_outcome(p, out, s, W_RETURN, r);
        return;
    }
    case S_EXPECT: {
        Form *f = eval_form(p, &s, x->e);
        oblige(p, &s, "expect_failed", x->start, x->end, source_of(x->e), f);
        break;
    }
    case S_BREAK: add_outcome(p, out, s, W_BREAK, NULL); return;
    case S_CONTINUE: add_outcome(p, out, s, W_CONTINUE, NULL); return;
    }
    add_outcome(p, out, s, W_NEXT, NULL);
}

static void run_block(Prover *p, State s, Block *b, Outcomes *out) {
    Outcomes now = {0};
    add_outcome(p, &now, s, W_NEXT, NULL);
    for (int i = 0; i < b->n; i++) {
        Outcomes next = {0};
        for (int j = 0; j < now.n; j++) {
            if (p->gave_up) break;
            run_stmt(p, fork_state(&now.v[j].s), b->v[i], &next);
        }
        free(now.v);
        memset(&now, 0, sizeof now);
        for (int j = 0; j < next.n; j++) {
            if (next.v[j].way == W_NEXT) vec_push(now, next.v[j]);
            else vec_push(*out, next.v[j]);
        }
        free(next.v);
        if (now.n > MAX_PATHS) p->gave_up = true;
    }
    for (int i = 0; i < now.n; i++) vec_push(*out, now.v[i]);
    free(now.v);
}

static void prove_decl(Prover *p, Decl *d) {
    int size = d->nslots > d->params.n + 1 ? d->nslots : d->params.n + 1;
    State s = {arena((size_t)size * sizeof *s.env), size, NULL};
    p->d = d;
    work = 0;
    for (int i = 0; i < d->params.n; i++) s.env[i] = unknown_new(p, &s, d->params.v[i].te->type);
    for (int i = 0; i < d->contracts.n; i++)
        if (!d->contracts.v[i].ensures) assume(&s, eval_form(p, &s, d->contracts.v[i].e));
    Outcomes out = {0};
    run_block(p, s, &d->body, &out);
    for (int i = 0; i < out.n && !p->gave_up; i++) {
        Outcome *o = &out.v[i];
        o->s.env[d->params.n] = o->ret ? o->ret : sym_agg(0, 0);
        for (int j = 0; j < d->contracts.n; j++) {
            Contract *c = &d->contracts.v[j];
            if (!c->ensures) continue;
            Form *f = eval_form(p, &o->s, c->e);
            oblige(p, &o->s, "ensures_failed", c->start, c->end, source_of(c->e), f);
        }
    }
    free(out.v);
}

/* What is known about one function or test. */
typedef struct {
    Decl *d;
    Prover pr;
    bool cached;
    bool holds;      /* its own conditions are proved */
    Decl *weak;      /* something it calls that is not proved */
} Result;

typedef struct {
    VEC(Result) v;
    Cache *cache;
    Program *p;
} Results;

static bool provable(Decl *d) { return d->kind == D_FN || d->kind == D_TEST; }

/* Types have no conditions of their own, but a `where` can call a function. */
static void settle(Results *rs, Decl *d) {
    Result r = {.d = d, .pr = {.p = rs->p}, .holds = true};
    char key[65] = "";
    if (rs->cache) cache_key(d, "prove", key);
    r.cached = cache_has(rs->cache, key);
    if (!r.cached && provable(d)) {
        prove_decl(&r.pr, d);
        r.holds = !r.pr.gave_up;
        for (int i = 0; i < r.pr.obs.n; i++) {
            if (r.pr.gave_up) r.pr.obs.v[i].proved = false;
            r.holds &= r.pr.obs.v[i].proved;
        }
        if (r.holds) cache_add(rs->cache, key);
    }
    d->proof = rs->v.n;
    vec_push(rs->v, r);
}

typedef struct {
    Results *rs;
    Decl *weak;
} Weak;

static void find_weak(void *ctx, Decl *t, int start, int end) {
    Weak *w = ctx;
    (void)start, (void)end;
    if (w->weak) return;
    Result *r = &w->rs->v.v[t->proof];
    if (!r->holds || r->weak) w->weak = t;
}

static Decl *weak_link(Results *rs, Decl *d) {
    Weak w = {rs, NULL};
    visit_refs(d, find_weak, &w);
    return w.weak;
}

static void put_result(Result *r, bool json, Buf *out) {
    Decl *d = r->d;
    bool proved = r->holds && !r->weak;
    const char *weak = r->weak ? decl_id(r->weak) : NULL;
    if (!json) {
        buf_printf(out, "%-8s %s ", proved ? "proved" : "unknown", decl_id(d));
        if (r->cached) buf_puts(out, "(unchanged)\n");
        else buf_printf(out, "(%d condition%s)\n", r->pr.obs.n, r->pr.obs.n == 1 ? "" : "s");
        if (r->pr.gave_up) buf_puts(out, "    too complex; split the function\n");
        if (weak) buf_printf(out, "    relies on `%s`, which is not proved\n", weak);
    } else {
        buf_puts(out, "{\"name\":");
        json_cstr(out, decl_id(d));
        buf_printf(out, ",\"status\":\"%s\"", proved ? "proved" : "unknown");
        if (r->cached) buf_puts(out, ",\"cached\":true");
        if (r->pr.gave_up) buf_puts(out, ",\"too_complex\":true");
        if (weak) {
            buf_puts(out, ",\"relies_on_unproved\":");
            json_cstr(out, weak);
        }
        buf_puts(out, ",\"conditions\":[");
    }
    for (int j = 0; j < r->pr.obs.n; j++) {
        Obligation *o = &r->pr.obs.v[j];
        int line, col;
        line_col(d->mod->src, d->mod->len, o->start, &line, &col);
        if (!json) {
            if (!o->proved && !r->pr.gave_up)
                buf_printf(out, "    %s:%d:%d: %s: %s\n", d->mod->path, line, col, o->kind, o->text);
            continue;
        }
        const char *node = node_at(d->mod, o->start, o->end);
        buf_printf(out, "%s{\"kind\":\"%s\",\"status\":\"%s\",\"node\":", j ? "," : "", o->kind,
                   o->proved ? "proved" : "unknown");
        json_cstr(out, node ? node : decl_id(d));
        buf_printf(out, ",\"line\":%d,\"column\":%d,\"condition\":", line, col);
        json_cstr(out, o->text);
        buf_putc(out, '}');
    }
    if (json) buf_puts(out, "]}");
}

int run_proofs(Program *p, const char *only, Cache *cache, bool json, Buf *out) {
    Results rs = {.cache = cache, .p = p};
    /* A proof trusts the functions it calls, in any module, so they are examined too. */
    char *wanted = arena((size_t)p->root->decls.n + 1);
    VEC(Decl *) all = {0};
    for (int i = 0; i < p->root->decls.n; i++) {
        Decl *d = p->root->decls.v[i];
        wanted[i] = provable(d) && (!only || strcmp(only, decl_id(d)) == 0);
        if (!wanted[i]) continue;
        Decl **v;
        int n = d->mark == 2 ? 0 : closure(d, &v);
        for (int j = 0; j < n; j++) {
            if (v[j]->mark == 2) continue;
            v[j]->mark = 2;
            vec_push(all, v[j]);
        }
        if (n) free(v);
    }
    for (int i = 0; i < all.n; i++)
        settle(&rs, all.v[i]);
    for (bool changed = true; changed;) {
        changed = false;
        for (int i = 0; i < rs.v.n; i++) {
            Result *r = &rs.v.v[i];
            if (r->weak) continue;
            r->weak = weak_link(&rs, r->d);
            changed |= r->weak != NULL;
        }
    }
    int proved = 0, unknown_count = 0;
    Buf list = {0};
    for (int i = 0; i < p->root->decls.n; i++) {
        if (!wanted[i]) continue;
        Result *r = &rs.v.v[p->root->decls.v[i]->proof];
        if (r->holds && !r->weak) proved++;
        else unknown_count++;
        if (json && list.len) buf_putc(&list, ',');
        put_result(r, json, &list);
    }
    if (json)
        buf_printf(out, "{\"ok\":%s,\"proved\":%d,\"unknown\":%d,\"declarations\":[%s]}\n",
                   unknown_count ? "false" : "true", proved, unknown_count, buf_str(&list));
    else
        buf_printf(out, "%s%d proved, %d unknown\n", buf_str(&list), proved, unknown_count);
    buf_free(&list);
    for (int i = 0; i < rs.v.n; i++) free(rs.v.v[i].pr.obs.v);
    free(rs.v.v);
    free(all.v);
    return unknown_count ? 1 : 0;
}
