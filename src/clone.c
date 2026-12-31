/* Factory: copies of unchecked syntax trees, for instantiating generics.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include <string.h>

#include "ast.h"

static TypeExpr *clone_type(TypeExpr *t) {
    if (!t) return NULL;
    TypeExpr *c = arena(sizeof *c);
    *c = *t;
    c->type = NULL;
    for (int i = 0; i < t->nargs; i++) c->args[i] = clone_type(t->args[i]);
    return c;
}

static Expr *clone_expr(Expr *e) {
    if (!e) return NULL;
    Expr *c = arena(sizeof *c);
    *c = *e;
    if (e->args) {
        c->args = arena(((size_t)e->nargs + 1) * sizeof *c->args);
        for (int i = 0; i < e->nargs; i++) c->args[i] = clone_expr(e->args[i]);
    }
    return c;
}

static Measure clone_measure(Measure *m) {
    Measure c = {0};
    for (int i = 0; i < m->n; i++) keep_push(c, clone_expr(m->v[i]));
    return c;
}

static Block clone_block(Block *b);

static Contract clone_contract(Contract k) {
    k.e = clone_expr(k.e);
    return k;
}

static Stmt *clone_stmt(Stmt *s) {
    Stmt *c = arena(sizeof *c);
    *c = *s;
    c->te = clone_type(s->te);
    c->e = clone_expr(s->e);
    c->body = clone_block(&s->body);
    c->els = clone_block(&s->els);
    memset(&c->arms, 0, sizeof c->arms);
    for (int i = 0; i < s->arms.n; i++) {
        Arm *a = arena(sizeof *a);
        *a = *s->arms.v[i];
        a->slots = arena(((size_t)a->nbinds + 1) * sizeof *a->slots);
        a->is = clone_expr(a->is);
        a->body = clone_block(&s->arms.v[i]->body);
        keep_push(c->arms, a);
    }
    memset(&c->invariants, 0, sizeof c->invariants);
    for (int i = 0; i < s->invariants.n; i++) keep_push(c->invariants, clone_contract(s->invariants.v[i]));
    c->measure = clone_measure(&s->measure);
    return c;
}

static Block clone_block(Block *b) {
    Block c = *b;
    c.v = NULL;
    c.n = c.cap = 0;
    for (int i = 0; i < b->n; i++) keep_push(c, clone_stmt(b->v[i]));
    return c;
}

static Params clone_params(Params *ps) {
    Params c = {0};
    for (int i = 0; i < ps->n; i++) {
        Param p = ps->v[i];
        p.te = clone_type(p.te);
        keep_push(c, p);
    }
    return c;
}

Decl *clone_decl(Decl *d) {
    Decl *c = arena(sizeof *c);
    *c = *d;
    c->params = clone_params(&d->params);
    memset(&c->variants, 0, sizeof c->variants);
    for (int i = 0; i < d->variants.n; i++) {
        Variant v = d->variants.v[i];
        v.fields = clone_params(&v.fields);
        keep_push(c->variants, v);
    }
    c->te = clone_type(d->te);
    c->e = clone_expr(d->e);
    memset(&c->contracts, 0, sizeof c->contracts);
    for (int i = 0; i < d->contracts.n; i++) keep_push(c->contracts, clone_contract(d->contracts.v[i]));
    c->measure = clone_measure(&d->measure);
    c->body = clone_block(&d->body);
    return c;
}
