/* Factory: the proof checker. This file decides what counts as a proof.
 *
 * It is written to be read. Every step either looks up something known, or
 * does one small calculation. Numbers that would overflow end the check.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include "verify.h"

#include <stdlib.h>
#include <string.h>

/* Lines during a check: a constant and the coefficients of terms. */
typedef struct {
    Term *t;
    Wide coef;
} WidePart;

typedef struct {
    Wide c;
    int n;
    WidePart *v;
} Row;

typedef struct {
    Form *f;
    bool sense;
} Known;

typedef struct {
    VEC(Known) known;
    int depth;
} Checker;

/* Add a formula known to be true or false, and what follows at once. */
static void learn(Checker *c, Form *f, bool sense) {
    Known k = {f, sense};
    vec_push(c->known, k);
    if (f->k == F_NOT) learn(c, f->a, !sense);
    if ((f->k == F_AND && sense) || (f->k == F_OR && !sense)) {
        learn(c, f->a, sense);
        learn(c, f->b, sense);
    }
}

static bool knows(Checker *c, Form *f, bool sense) {
    for (int i = 0; i < c->known.n; i++)
        if (c->known.v[i].f == f && c->known.v[i].sense == sense) return true;
    return false;
}

static bool clash(Checker *c) {
    for (int i = 0; i < c->known.n; i++) {
        Known a = c->known.v[i];
        if ((a.f->k == F_TRUE && !a.sense) || (a.f->k == F_FALSE && a.sense)) return true;
        if (a.f->k != F_ATOM || !a.sense) continue;
        for (int j = 0; j < c->known.n; j++) {
            Known b = c->known.v[j];
            if (b.f->k == F_ATOM && b.f->t == a.f->t && !b.sense) return true;
        }
    }
    return false;
}

/* Whether p equals sign * q + add. */
static bool same(Lin *p, Lin *q, int sign, int add) {
    if (p->n != q->n || p->c != sign * q->c + add) return false;
    for (int i = 0; i < p->n; i++) {
        if (q->v[i].coef == INT64_MIN) return false;
        if (p->v[i].t != q->v[i].t || p->v[i].coef != sign * q->v[i].coef) return false;
    }
    return true;
}

/* Whether "l <= 0" is one of the known facts, or an integer reading of one. */
static bool known_line(Checker *c, Lin *l) {
    for (int i = 0; i < c->known.n; i++) {
        Known k = c->known.v[i];
        if (k.f->k == F_LE && k.sense && same(l, k.f->lin, 1, 0)) return true;
        if (k.f->k == F_LE && !k.sense && same(l, k.f->lin, -1, 1)) return true; /* not m <= 0: 1 - m <= 0 */
        if (k.f->k == F_EQ && k.sense && (same(l, k.f->lin, 1, 0) || same(l, k.f->lin, -1, 0))) return true;
    }
    return false;
}

/* r = ka * a + kb * b, for sorted parts. */
static bool combine(Row *a, Wide ka, Row *b, Wide kb, Row *r) {
    Wide x, y;
    r->v = xmalloc((size_t)(a->n + b->n + 1) * sizeof *r->v);
    r->n = 0;
    if (__builtin_mul_overflow(a->c, ka, &x) || __builtin_mul_overflow(b->c, kb, &y) ||
        __builtin_add_overflow(x, y, &r->c))
        return false;
    for (int i = 0, j = 0; i < a->n || j < b->n;) {
        bool left = j == b->n || (i < a->n && a->v[i].t->id <= b->v[j].t->id);
        Term *t = left ? a->v[i].t : b->v[j].t;
        x = y = 0;
        if (i < a->n && a->v[i].t == t && __builtin_mul_overflow(a->v[i++].coef, ka, &x)) return false;
        if (j < b->n && b->v[j].t == t && __builtin_mul_overflow(b->v[j++].coef, kb, &y)) return false;
        if (__builtin_add_overflow(x, y, &x)) return false;
        if (x != 0) r->v[r->n++] = (WidePart){t, x};
    }
    return true;
}

/* If s + c <= 0 and d divides every coefficient of s, then s/d + ceil(c/d) <= 0,
 * because s/d is an integer. */
static bool divide(Row *r, Wide d) {
    if (d == 1) return true;
    if (d < 1) return false;
    for (int i = 0; i < r->n; i++) {
        if (r->v[i].coef % d != 0) return false;
        r->v[i].coef /= d;
    }
    r->c = r->c / d + (r->c % d > 0);
    return true;
}

static bool check_lines(Checker *c, Cert *cert) {
    int n = cert->nlines, done = 0;
    if (n < 1) return false;
    Row *rows = xmalloc((size_t)n * sizeof *rows);
    bool ok = true;
    for (; ok && done < n; done++) {
        Line *l = &cert->lines[done];
        Row *r = &rows[done];
        *r = (Row){0};
        if (l->known) {
            ok = known_line(c, l->known);
            r->c = l->known->c;
            r->n = l->known->n;
            r->v = xmalloc((size_t)(r->n + 1) * sizeof *r->v);
            for (int i = 0; i < r->n; i++) r->v[i] = (WidePart){l->known->v[i].t, l->known->v[i].coef};
        } else {
            ok = l->a >= 0 && l->a < done && l->b >= 0 && l->b < done && l->ka > 0 && l->kb > 0 &&
                 combine(&rows[l->a], l->ka, &rows[l->b], l->kb, r);
        }
        ok = ok && divide(r, l->divisor);
    }
    ok = ok && rows[n - 1].n == 0 && rows[n - 1].c > 0;
    for (int i = 0; i < done; i++) free(rows[i].v);
    free(rows);
    return ok;
}

static bool check(Checker *c, Cert *cert);

static bool check_case(Checker *c, Form *f, bool sense, Cert *cert) {
    int mark = c->known.n;
    learn(c, f, sense);
    bool ok = check(c, cert);
    c->known.n = mark;
    return ok;
}

/* The case "sign * l + 1 <= 0", which says that l is below or above zero. */
static bool check_side(Checker *c, Lin *l, int sign, Cert *cert) {
    Lin side = {.c = sign * l->c + 1, .n = l->n, .v = arena(((size_t)l->n + 1) * sizeof *side.v)};
    for (int i = 0; i < l->n; i++) {
        if (l->v[i].coef == INT64_MIN) return false;
        side.v[i] = (Part){l->v[i].t, sign * l->v[i].coef};
    }
    Lin *kept = arena(sizeof *kept);
    *kept = side;
    Form *f = arena(sizeof *f);
    *f = (Form){.k = F_LE, .lin = kept};
    return check_case(c, f, true, cert);
}

static bool check(Checker *c, Cert *cert) {
    if (!cert || ++c->depth > 100000) return false;
    switch (cert->k) {
    case CERT_CLASH: return clash(c);
    case CERT_LINES: return check_lines(c, cert);
    case CERT_SPLIT: {
        Form *f = cert->f;
        if (!knows(c, f, cert->sense)) return false;
        /* a or b holds; not both of a and b hold; an integer that is not zero is below or above it */
        if ((f->k == F_OR && cert->sense) || (f->k == F_AND && !cert->sense))
            return check_case(c, f->a, cert->sense, cert->left) && check_case(c, f->b, cert->sense, cert->right);
        if (f->k == F_EQ && !cert->sense)
            return check_side(c, f->lin, 1, cert->left) && check_side(c, f->lin, -1, cert->right);
        return false;
    }
    }
    return false;
}

bool verify(Facts *facts, Form *goal, Cert *cert) {
    Checker c = {0};
    /* To show the goal, suppose the opposite and refute it. */
    learn(&c, goal, false);
    for (; facts; facts = facts->next) learn(&c, facts->f, true);
    bool ok = check(&c, cert);
    free(c.known.v);
    return ok;
}
