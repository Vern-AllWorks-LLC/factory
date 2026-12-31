/* Factory: structural queries, hashes and edits.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include "query.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "project.h"

/* ---- walking the tree ---- */

typedef struct {
    Buf path;
    void (*fn)(void *, Node *);
    void *ctx;
} Walk;

static size_t descend(Walk *w, const char *part, int index) {
    size_t mark = w->path.len;
    if (mark) buf_putc(&w->path, '.');
    buf_puts(&w->path, part);
    if (index >= 0) buf_printf(&w->path, ".%d", index);
    return mark;
}

static void ascend(Walk *w, size_t mark) {
    w->path.len = mark;
    w->path.p[mark] = 0;
}

static void report(Walk *w, const char *kind, int start, int end, Expr *e, Stmt *s, Decl *d) {
    Node n = {buf_str(&w->path), kind, start, end, e, s, d};
    w->fn(w->ctx, &n);
}

static const char *expr_kind(ExprKind k) {
    static const char *const names[] = {
        [E_INT] = "int", [E_FLOAT] = "float", [E_BOOL] = "bool", [E_TEXT] = "text", [E_UNIT] = "unit",
        [E_LIST] = "list", [E_NAME] = "name", [E_LOCAL] = "local", [E_CONST] = "const", [E_CALL] = "call",
        [E_CONSTRUCT] = "construct", [E_RECORD] = "record", [E_VARIANT] = "variant", [E_REFINE] = "refine",
        [E_REFINE_FROM] = "refine_from", [E_FIELD] = "field", [E_BINARY] = "binary", [E_UNARY] = "unary",
        [E_TRY] = "try", [E_HOLE] = "hole", [E_PARALLEL] = "parallel",
        [E_WITHIN] = "within"};
    return names[k];
}

static void walk_expr(Walk *w, Expr *e, const char *part, int index) {
    size_t mark = descend(w, part, index);
    report(w, expr_kind(e->kind), e->start, e->end, e, NULL, NULL);
    for (int i = 0; i < e->nargs; i++) {
        if (e->kind == E_BINARY) walk_expr(w, e->args[i], i ? "right" : "left", -1);
        else if (e->kind == E_UNARY || e->kind == E_TRY) walk_expr(w, e->args[i], "operand", -1);
        else if (e->kind == E_PARALLEL) walk_expr(w, e->args[i], i == 0 ? "call" : i == 1 ? "list" : "limit", -1);
        else if (e->kind == E_WITHIN) walk_expr(w, e->args[i], i ? "milliseconds" : "clock", -1);
        else if (e->kind == E_FIELD) walk_expr(w, e->args[i], "object", -1);
        else if (e->kind == E_LIST) walk_expr(w, e->args[i], "items", i);
        else if (e->labels && e->labels[i]) walk_expr(w, e->args[i], e->labels[i], -1);
        else walk_expr(w, e->args[i], "args", i);
    }
    ascend(w, mark);
}

static void walk_block(Walk *w, Block *b, const char *part);

static void walk_stmt(Walk *w, Stmt *s, const char *part, int index) {
    static const char *const names[] = {"let", "var", "set", "if", "while", "for", "match",
                                        "return", "expect", "do", "break", "continue", "parallel"};
    size_t mark = descend(w, part, index);
    report(w, names[s->kind], s->start, s->end, NULL, s, NULL);
    if (s->e) walk_expr(w, s->e, s->kind == S_IF || s->kind == S_WHILE ? "condition" : s->kind == S_PARALLEL ? "limit" : "value", -1);
    for (int i = 0; i < s->invariants.n; i++) walk_expr(w, s->invariants.v[i].e, "invariant", i);
    for (int i = 0; i < s->measure.n; i++) walk_expr(w, s->measure.v[i], "decreases", i);
    if (s->kind == S_IF || s->kind == S_WHILE || s->kind == S_FOR || s->kind == S_PARALLEL)
        walk_block(w, &s->body, s->kind == S_IF ? "then" : "body");
    if (s->has_else) walk_block(w, &s->els, "else");
    for (int i = 0; i < s->arms.n; i++) {
        size_t m = descend(w, s->arms.v[i]->variant, -1);
        report(w, "arm", s->arms.v[i]->start, s->arms.v[i]->body.end, NULL, NULL, NULL);
        walk_block(w, &s->arms.v[i]->body, "body");
        ascend(w, m);
    }
    ascend(w, mark);
}

static void walk_block(Walk *w, Block *b, const char *part) {
    for (int i = 0; i < b->n; i++) walk_stmt(w, b->v[i], part, i);
}

static void walk_params(Walk *w, Params *ps, const char *part, const char *kind) {
    for (int i = 0; i < ps->n; i++) {
        size_t a = descend(w, part, -1), b = descend(w, ps->v[i].name, -1);
        report(w, kind, ps->v[i].start, ps->v[i].end, NULL, NULL, NULL);
        ascend(w, b);
        ascend(w, a);
    }
}

const char *decl_id(Decl *d) { return d->kind == D_TEST ? arena_printf("test:%s", d->name) : d->name; }

static const char *decl_kind(Decl *d) {
    static const char *const names[] = {"record", "enum", "refinement", "const", "fn", "test"};
    return d->foreign ? "foreign fn" : names[d->kind];
}

static void walk_decl(Walk *w, Decl *d) {
    size_t mark = descend(w, decl_id(d), -1);
    report(w, decl_kind(d), d->start, d->end, NULL, NULL, d);
    walk_params(w, &d->params, d->kind == D_RECORD ? "fields" : "params", d->kind == D_RECORD ? "field_type" : "param");
    for (int j = 0; j < d->variants.n; j++) {
        size_t a = descend(w, "variants", -1), b = descend(w, d->variants.v[j].name, -1);
        report(w, "variant_type", d->variants.v[j].start, d->variants.v[j].end, NULL, NULL, NULL);
        ascend(w, b);
        ascend(w, a);
    }
    int req = 0, ens = 0;
    for (int j = 0; j < d->contracts.n; j++) {
        Contract *c = &d->contracts.v[j];
        walk_expr(w, c->e, c->ensures ? "ensures" : "requires", c->ensures ? ens++ : req++);
    }
    for (int j = 0; j < d->measure.n; j++) walk_expr(w, d->measure.v[j], "decreases", j);
    if (d->e) walk_expr(w, d->e, d->kind == D_REFINE ? "where" : "value", -1);
    walk_block(w, &d->body, "body");
    ascend(w, mark);
}

void visit_nodes(Module *m, void (*fn)(void *, Node *), void *ctx) {
    Walk w = {.fn = fn, .ctx = ctx};
    for (int i = 0; i < m->decls.n; i++) walk_decl(&w, m->decls.v[i]);
    buf_free(&w.path);
}

void visit_decl_nodes(Decl *d, void (*fn)(void *, Node *), void *ctx) {
    Walk w = {.fn = fn, .ctx = ctx};
    walk_decl(&w, d);
    buf_free(&w.path);
}

typedef struct {
    int start, end, best;
    char *id;
} Smallest;

static void smallest(void *ctx, Node *n) {
    Smallest *s = ctx;
    if (n->start > s->start || n->end < s->end || n->end - n->start > s->best) return;
    s->best = n->end - n->start;
    free(s->id);
    size_t size = strlen(n->id) + 1;
    s->id = xmalloc(size);
    memcpy(s->id, n->id, size);
}

const char *node_at(Module *m, int start, int end) {
    Smallest s = {start, end, m->len + 1, NULL};
    visit_nodes(m, smallest, &s);
    if (!s.id) return NULL;
    const char *r = arena_strn(s.id, strlen(s.id));
    free(s.id);
    return r;
}

typedef struct {
    const char *id;
    Node *out;
    bool found;
} Lookup;

static void lookup(void *ctx, Node *n) {
    Lookup *l = ctx;
    if (l->found || strcmp(n->id, l->id) != 0) return;
    *l->out = *n;
    l->out->id = l->id;
    l->found = true;
}

bool find_node(Module *m, const char *id, Node *out) {
    Lookup l = {id, out, false};
    visit_nodes(m, lookup, &l);
    return l.found;
}

Decl *find_symbol(Module *m, const char *id) {
    for (int i = 0; i < m->decls.n; i++)
        if (strcmp(decl_id(m->decls.v[i]), id) == 0) return m->decls.v[i];
    return NULL;
}

/* ---- references ---- */

typedef struct {
    void (*fn)(void *, Decl *, int, int);
    void *ctx;
} Refs;

static void refs_type(Refs *r, TypeExpr *t) {
    if (!t) return;
    if (t->type && t->type->kind == TY_NAMED) r->fn(r->ctx, decl_origin(t->type->decl), t->name_start, t->name_end);
    for (int i = 0; i < t->nargs; i++) refs_type(r, t->args[i]);
}

static void refs_expr(Refs *r, Expr *e) {
    if (e->decl) r->fn(r->ctx, decl_origin(e->decl), e->name_start, e->name_end);
    for (int i = 0; i < e->nargs; i++) refs_expr(r, e->args[i]);
}

static void refs_block(Refs *r, Block *b) {
    for (int i = 0; i < b->n; i++) {
        Stmt *s = b->v[i];
        refs_type(r, s->te);
        if (s->e) refs_expr(r, s->e);
        for (int j = 0; j < s->invariants.n; j++) refs_expr(r, s->invariants.v[j].e);
        for (int j = 0; j < s->measure.n; j++) refs_expr(r, s->measure.v[j]);
        refs_block(r, &s->body);
        refs_block(r, &s->els);
        for (int j = 0; j < s->arms.n; j++) {
            Arm *a = s->arms.v[j];
            if (a->decl) r->fn(r->ctx, a->decl, a->name_start, a->name_end);
            refs_block(r, &a->body);
        }
    }
}

void visit_refs(Decl *d, void (*fn)(void *, Decl *, int, int), void *ctx) {
    Refs r = {fn, ctx};
    for (int i = 0; i < d->params.n; i++) refs_type(&r, d->params.v[i].te);
    for (int i = 0; i < d->variants.n; i++)
        for (int j = 0; j < d->variants.v[i].fields.n; j++) refs_type(&r, d->variants.v[i].fields.v[j].te);
    refs_type(&r, d->te);
    if (d->e) refs_expr(&r, d->e);
    for (int i = 0; i < d->contracts.n; i++) refs_expr(&r, d->contracts.v[i].e);
    for (int i = 0; i < d->measure.n; i++) refs_expr(&r, d->measure.v[i]);
    refs_block(&r, &d->body);
}

typedef VEC(Decl *) DeclSet;

/* ---- groups of functions that can call each other (Tarjan's algorithm) ---- */

typedef struct {
    DeclSet stack;
    int next, groups;
} Groups;

typedef struct {
    Groups *g;
    Decl *from;
} Edge;

static void group_from(Groups *g, Decl *d);

/* stamp is the order of discovery, stamp_index the earliest decl reachable,
 * and mark tells whether the decl is still on the stack. */
static void group_edge(void *ctx, Decl *t, int start, int end) {
    Edge *e = ctx;
    (void)start, (void)end;
    if (t == e->from) t->recursive = true;
    if (!t->group && !t->stamp) {
        group_from(e->g, t);
        if (t->stamp_index < e->from->stamp_index) e->from->stamp_index = t->stamp_index;
    } else if (!t->group && t->stamp < e->from->stamp_index) {
        e->from->stamp_index = t->stamp;
    }
}

static void group_from(Groups *g, Decl *d) {
    d->stamp = d->stamp_index = ++g->next;
    vec_push(g->stack, d);
    Edge e = {g, d};
    visit_refs(d, group_edge, &e);
    if (d->stamp_index != d->stamp) return;
    g->groups++;
    int first = g->stack.n;
    bool tangled = false;
    do tangled |= g->stack.v[--first]->kind <= D_REFINE;
    while (g->stack.v[first] != d);
    bool alone = first == g->stack.n - 1;
    for (int i = first; i < g->stack.n; i++) {
        Decl *t = g->stack.v[i];
        t->group = g->groups;
        t->recursive |= !alone;
        t->tangled = tangled && !alone;
    }
    g->stack.n = first;
}

void find_groups(Program *p) {
    Groups g = {0};
    if (p->root->decls.n && p->root->decls.v[0]->group) return;
    for (int i = 0; i < p->mods.n; i++)
        for (int j = 0; j < p->mods.v[i]->decls.n; j++) p->mods.v[i]->decls.v[j]->stamp = 0;
    for (int i = 0; i < p->mods.n; i++)
        for (int j = 0; j < p->mods.v[i]->decls.n; j++)
            if (!p->mods.v[i]->decls.v[j]->group) group_from(&g, p->mods.v[i]->decls.v[j]);
    free(g.stack.v);
    /* closure() numbers its sets from one. */
    for (int i = 0; i < p->mods.n; i++)
        for (int j = 0; j < p->mods.v[i]->decls.n; j++) p->mods.v[i]->decls.v[j]->stamp = 0;
}

/* ---- hashes ---- */

void decl_hash(Decl *d, char out[65]) {
    Buf b = {0};
    fmt_decl(&b, d, false);
    sha256_hex(buf_str(&b), b.len, out);
    buf_free(&b);
}

static void collect(void *ctx, Decl *t, int start, int end) {
    DeclSet *s = ctx;
    (void)start, (void)end;
    for (int i = 0; i < s->n; i++)
        if (s->v[i] == t) return;
    vec_push(*s, t);
}

typedef struct {
    DeclSet set;
    int stamp;
} Reach;

static void reach(void *ctx, Decl *t, int start, int end) {
    Reach *r = ctx;
    (void)start, (void)end;
    if (t->stamp == r->stamp) return;
    t->stamp = r->stamp;
    t->stamp_index = r->set.n;
    vec_push(r->set, t);
}

int closure(Decl *d, Decl ***out) {
    int *stamps = heap_data(HEAP_STAMP, sizeof *stamps);
    Reach r = {.stamp = ++*stamps};
    reach(&r, d, 0, 0);
    for (int i = 0; i < r.set.n; i++) visit_refs(r.set.v[i], reach, &r);
    *out = r.set.v;
    return r.set.n;
}

/* Uses the numbering that closure() just gave. */
static void put_edge(void *ctx, Decl *t, int start, int end) {
    (void)start, (void)end;
    buf_printf(ctx, " %d", t->stamp_index);
}

/* Hash the graph: each declaration's text, and which one each of its names means. */
void closure_hash(Decl *d, char out[65]) {
    Buf b = {0};
    Decl **v;
    int n = closure(d, &v);
    for (int i = 0; i < n; i++) {
        char h[65];
        decl_hash(v[i], h);
        buf_puts(&b, h);
        visit_refs(v[i], put_edge, &b);
        buf_putc(&b, '\n');
    }
    sha256_hex(buf_str(&b), b.len, out);
    buf_free(&b);
    free(v);
}

void program_hash(Program *p, char out[65]) {
    Buf b = {0};
    for (int i = 0; i < p->order.n; i++)
        for (int j = 0; j < p->order.v[i]->decls.n; j++) {
            char h[65];
            decl_hash(p->order.v[i]->decls.v[j], h);
            buf_puts(&b, h);
        }
    sha256_hex(buf_str(&b), b.len, out);
    buf_free(&b);
}

typedef struct {
    DeclSet *set;
    bool hit;
} Uses;

static void uses(void *ctx, Decl *t, int start, int end) {
    Uses *u = ctx;
    (void)start, (void)end;
    for (int i = 0; i < u->set->n; i++) u->hit |= u->set->v[i] == t;
}

int dependents(Program *p, Decl *d, Decl ***out) {
    DeclSet set = {0};
    vec_push(set, d);
    for (int before = 0; before != set.n;) {
        before = set.n;
        for (int i = 0; i < p->mods.n; i++)
            for (int j = 0; j < p->mods.v[i]->decls.n; j++) {
                Uses u = {&set, false};
                visit_refs(p->mods.v[i]->decls.v[j], uses, &u);
                if (u.hit) collect(&set, p->mods.v[i]->decls.v[j], 0, 0);
            }
    }
    /* Leave out d itself. */
    memmove(set.v, set.v + 1, (size_t)(set.n - 1) * sizeof *set.v);
    *out = set.v;
    return set.n - 1;
}

/* ---- JSON output ---- */

static void put_span(Buf *b, Module *m, int start, int end) {
    int line, col;
    line_col(m->src, m->len, start, &line, &col);
    buf_printf(b, "\"span\":{\"start\":%d,\"end\":%d,\"line\":%d,\"column\":%d}", start, end, line, col);
}

typedef struct {
    Buf *out;
    Module *m;
    bool first, text;
} NodeList;

static void put_node(void *ctx, Node *n) {
    NodeList *l = ctx;
    char hash[65];
    if (!l->first) buf_putc(l->out, ',');
    l->first = false;
    buf_puts(l->out, "{\"id\":");
    json_cstr(l->out, n->id);
    buf_printf(l->out, ",\"kind\":\"%s\"", n->kind);
    if (n->e && n->e->type) {
        buf_puts(l->out, ",\"type\":");
        json_cstr(l->out, type_name(n->e->type));
    }
    if (n->e && (n->e->kind == E_LOCAL || n->e->kind == E_CONST || n->e->kind == E_CALL)) {
        buf_puts(l->out, ",\"name\":");
        json_cstr(l->out, n->e->mod ? arena_printf("%s.%s", n->e->mod, n->e->name) : n->e->name);
    }
    if (n->s && n->s->name) {
        buf_puts(l->out, ",\"name\":");
        json_cstr(l->out, n->s->name);
    }
    buf_putc(l->out, ',');
    put_span(l->out, l->m, n->start, n->end);
    if (l->text) {
        sha256_hex(l->m->src + n->start, (size_t)(n->end - n->start), hash);
        buf_printf(l->out, ",\"hash\":\"%s\",\"text\":", hash);
        json_str(l->out, l->m->src + n->start, (size_t)(n->end - n->start));
    }
    buf_putc(l->out, '}');
}

int cmd_ast(Program *p, Buf *out) {
    NodeList l = {out, p->root, true, false};
    buf_puts(out, "{\"file\":");
    json_cstr(out, p->root->path);
    buf_puts(out, ",\"nodes\":[");
    visit_nodes(p->root, put_node, &l);
    buf_puts(out, "]}\n");
    return 0;
}

int cmd_hash(Program *p, Buf *out) {
    char h[65];
    sha256_hex(p->root->src, (size_t)p->root->len, h);
    buf_printf(out, "{\"file_hash\":\"sha256:%s\"", h);
    program_hash(p, h);
    buf_printf(out, ",\"program_hash\":\"sha256:%s\",\"definitions\":[", h);
    for (int i = 0; i < p->root->decls.n; i++) {
        Decl *d = p->root->decls.v[i];
        buf_puts(out, i ? ",{\"name\":" : "{\"name\":");
        json_cstr(out, decl_id(d));
        decl_hash(d, h);
        buf_printf(out, ",\"hash\":\"%s\"", h);
        closure_hash(d, h);
        buf_printf(out, ",\"closure_hash\":\"%s\"}", h);
    }
    buf_puts(out, "]}\n");
    return 0;
}

static void put_effects(Buf *out, Decl *d) {
    buf_puts(out, "\"effects\":[");
    bool first = true;
    for (int i = 0; i < d->params.n; i++) {
        Type *t = d->params.v[i].te->type;
        if (!t || t->kind != TY_CAP) continue;
        buf_printf(out, "%s\"%s\"", first ? "" : ",", cap_names[t->cap]);
        first = false;
    }
    buf_putc(out, ']');
}

static void put_doc(Buf *out, const char *key, Comments *c) {
    Buf t = {0};
    for (int i = 0; i < c->n; i++) buf_printf(&t, "%s%s", i ? " " : "", c->v[i]);
    buf_printf(out, "\"%s\":", key);
    json_str(out, buf_str(&t), t.len);
    buf_free(&t);
}

int cmd_schema(Program *p, const char *name, Buf *out) {
    bool first = true;
    Buf list = {0};
    for (int i = 0; i < p->root->decls.n; i++) {
        Decl *d = p->root->decls.v[i];
        if (name ? strcmp(d->name, name) != 0 : d->kind != D_FN || strcmp(d->name, "main") == 0) continue;
        if (d->kind == D_TEST || d->kind == D_CONST || d->foreign) continue;
        const char *why = NULL;
        for (int j = 0; j < d->params.n && !why; j++)
            if (d->params.v[j].te->type->kind != TY_CAP) why = json_unsupported(d->params.v[j].te->type);
        if (d->kind != D_FN && !why) why = json_unsupported(d->type);
        if (why && !name) continue;
        if (why) {
            buf_puts(out, "{\"ok\":false,\"error\":");
            json_cstr(out, arena_printf("`%s` has no JSON form: %s", name, why));
            buf_puts(out, "}\n");
            return 1;
        }
        if (!first) buf_putc(&list, ',');
        first = false;
        buf_puts(&list, "{\"name\":");
        json_cstr(&list, d->name);
        buf_putc(&list, ',');
        put_doc(&list, "description", &d->comments);
        if (d->kind == D_FN) {
            buf_putc(&list, ',');
            put_effects(&list, d);
            buf_puts(&list, ",\"input_schema\":");
            json_schema_params(&list, &d->params);
        } else {
            buf_puts(&list, ",\"schema\":");
            json_schema_type(&list, d->type);
        }
        buf_putc(&list, '}');
    }
    if (name && first) {
        buf_puts(out, "{\"ok\":false,\"error\":");
        json_cstr(out, arena_printf("there is no function or type named `%s`", name));
        buf_puts(out, "}\n");
        return 1;
    }
    if (name) buf_printf(out, "%s\n", buf_str(&list));
    else buf_printf(out, "[%s]\n", buf_str(&list));
    buf_free(&list);
    return 0;
}

static int query_error(Buf *out, const char *msg) {
    buf_puts(out, "{\"ok\":false,\"error\":");
    json_cstr(out, msg);
    buf_puts(out, "}\n");
    return 1;
}

typedef struct {
    Buf *out;
    Decl *want, *in;
    bool first;
} RefList;

static void put_ref(void *ctx, Decl *t, int start, int end) {
    RefList *l = ctx;
    if (t != l->want) return;
    buf_puts(l->out, l->first ? "{\"file\":" : ",{\"file\":");
    l->first = false;
    json_cstr(l->out, l->in->mod->path);
    const char *node = node_at(l->in->mod, start, end);
    buf_puts(l->out, ",\"node\":");
    json_cstr(l->out, node ? node : decl_id(l->in));
    buf_putc(l->out, ',');
    put_span(l->out, l->in->mod, start, end);
    buf_putc(l->out, '}');
}

static void put_decls(Buf *out, Decl **v, int n) {
    buf_putc(out, '[');
    for (int i = 0; i < n; i++) {
        buf_puts(out, i ? ",{\"file\":" : "{\"file\":");
        json_cstr(out, v[i]->mod->path);
        buf_puts(out, ",\"name\":");
        json_cstr(out, decl_id(v[i]));
        buf_putc(out, '}');
    }
    buf_putc(out, ']');
}

static void put_symbols(Program *p, Buf *out) {
    buf_puts(out, "{\"symbols\":[");
    for (int i = 0; i < p->root->decls.n; i++) {
        Decl *d = p->root->decls.v[i];
        Buf sig = {0};
        fmt_signature(&sig, d);
        while (sig.len && sig.p[sig.len - 1] == '\n') sig.len--;
        buf_puts(out, i ? ",{\"id\":" : "{\"id\":");
        json_cstr(out, decl_id(d));
        buf_printf(out, ",\"kind\":\"%s\",\"signature\":", decl_kind(d));
        json_str(out, buf_str(&sig), sig.len);
        if (d->kind == D_FN) {
            buf_putc(out, ',');
            put_effects(out, d);
        }
        if (d->comments.n) {
            buf_putc(out, ',');
            put_doc(out, "doc", &d->comments);
        }
        buf_putc(out, ',');
        put_span(out, p->root, d->start, d->end);
        buf_putc(out, '}');
        buf_free(&sig);
    }
    buf_puts(out, "]}\n");
}

static void refs_elsewhere(void *ctx, Program *user, Decl *target) {
    RefList *l = ctx;
    l->want = target;
    for (int i = 0; i < user->root->decls.n; i++) {
        l->in = user->root->decls.v[i];
        visit_refs(l->in, put_ref, l);
    }
}

static void impact_elsewhere(void *ctx, Program *user, Decl *target) {
    Buf *out = ctx, list = {0};
    Decl **v;
    int n = dependents(user, target, &v), own = 0;
    for (int i = 0; i < n; i++)
        if (v[i]->mod == user->root) v[own++] = v[i];
    put_decls(&list, v, own);
    free(v);
    if (own) buf_printf(out, "%s%.*s", out->p[out->len - 1] == '[' ? "" : ",", (int)list.len - 2, buf_str(&list) + 1);
    buf_free(&list);
}

int cmd_query(Program *p, int argc, char **argv, Buf *out) {
    const char *what = argc ? argv[0] : "";
    if (strcmp(what, "symbols") == 0 && argc == 1) return put_symbols(p, out), 0;
    if (argc != 2) return query_error(out, "use: symbols | node ID | at LINE:COLUMN | refs NAME | impact NAME");
    const char *arg = argv[1];
    if (strcmp(what, "node") == 0 || strcmp(what, "at") == 0) {
        if (strcmp(what, "at") == 0) {
            int line, col, off = 0;
            char extra;
            if (sscanf(arg, "%d:%d%c", &line, &col, &extra) != 2 || line < 1 || col < 1)
                return query_error(out, "write the position as LINE:COLUMN");
            for (; line > 1 && off < p->root->len; off++) line -= p->root->src[off] == '\n';
            off += col - 1;
            arg = line == 1 && off <= p->root->len ? node_at(p->root, off, off) : NULL;
            if (!arg) return query_error(out, "there is no node at that position");
        }
        Node n;
        if (!find_node(p->root, arg, &n)) return query_error(out, arena_printf("there is no node `%s`", arg));
        NodeList l = {out, p->root, true, true};
        put_node(&l, &n);
        buf_putc(out, '\n');
        return 0;
    }
    Decl *d = find_symbol(p->root, arg);
    if (!d) return query_error(out, arena_printf("there is no declaration `%s`", arg));
    if (strcmp(what, "refs") == 0) {
        RefList l = {out, d, NULL, true};
        buf_puts(out, "{\"refs\":[");
        for (int i = 0; i < p->mods.n; i++)
            for (int j = 0; j < p->mods.v[i]->decls.n; j++) {
                l.in = p->mods.v[i]->decls.v[j];
                visit_refs(l.in, put_ref, &l);
            }
        project_uses(p, d, refs_elsewhere, &l);
        buf_puts(out, "]}\n");
        return 0;
    }
    if (strcmp(what, "impact") == 0) {
        Decl **v;
        int n = dependents(p, d, &v);
        buf_puts(out, "{\"impact\":");
        put_decls(out, v, n);
        out->len--; /* the list goes on */
        project_uses(p, d, impact_elsewhere, out);
        buf_puts(out, "]}\n");
        free(v);
        return 0;
    }
    return query_error(out, "use: symbols | node ID | at LINE:COLUMN | refs NAME | impact NAME");
}

/* ---- edits ---- */

/* Check edited text, then report and optionally write its canonical form. */
static int finish_edit(const char *path, Program *before, const char *text, Decl *touched, bool write, Buf *out) {
    Program *after = load_program(path, text);
    check_program(after);
    /* An edit may leave errors that were there before, but must not add any. */
    bool ok = after->root->parsed_ok && (after->errors == 0 || after->errors < before->errors);
    Buf src = {0};
    if (after->root->parsed_ok) fmt_module(&src, after->root);
    bool written = false;
    const char *error = NULL;
    /* Other files may import this one. */
    Buf others = {0};
    if (ok) {
        Changes c = {0};
        Change own = {before->root->path, arena_strn(buf_str(&src), src.len)};
        keep_push(c, own);
        ok = project_change(&c, false, &others);
        if (!ok) error = "files that import this one would break; see `files`, and use `factory edit --batch` to change them together";
    }
    if (ok && write) {
        written = write_file_atomic(path, buf_str(&src), src.len);
        if (!written) error = strerror(errno), ok = false;
    }
    buf_printf(out, "{\"ok\":%s,\"written\":%s", ok ? "true" : "false", written ? "true" : "false");
    if (error) {
        buf_puts(out, ",\"error\":");
        json_cstr(out, error);
    }
    if (touched) {
        Decl *now = find_symbol(after->root, decl_id(touched));
        Buf a = {0}, b = {0};
        fmt_signature(&a, touched);
        if (now) fmt_signature(&b, now);
        Decl **v;
        int n = dependents(before, touched, &v);
        buf_puts(out, ",\"declaration\":");
        json_cstr(out, decl_id(touched));
        buf_printf(out, ",\"signature_changed\":%s,\"impact\":",
                   strcmp(buf_str(&a), buf_str(&b)) != 0 ? "true" : "false");
        put_decls(out, v, n);
        free(v);
        buf_free(&a);
        buf_free(&b);
    }
    buf_puts(out, ",\"diagnostics\":");
    /* The result is written in canonical form, so that warning would mislead. */
    int kept = 0;
    for (int i = 0; i < after->diags.n; i++)
        if (strcmp(after->diags.v[i]->code, "NOT_CANONICAL") != 0) after->diags.v[kept++] = after->diags.v[i];
    after->diags.n = kept;
    diags_json(after, out);
    const char *files = strstr(buf_str(&others), ",\"files\":");
    if (!ok && error && files) buf_puts(out, files);
    buf_free(&others);
    if (ok && !write) {
        buf_puts(out, ",\"source\":");
        json_str(out, buf_str(&src), src.len);
    }
    buf_puts(out, "}\n");
    buf_free(&src);
    return ok ? 0 : 1;
}

static Program *open_for_edit(const char *path, Buf *out) {
    Program *p = load_program(path, NULL);
    if (!p) {
        query_error(out, arena_printf("cannot read `%s`: %s", path, strerror(errno)));
        return NULL;
    }
    if (!p->root->parsed_ok) {
        query_error(out, "the file has syntax errors; run `factory check` and repair them first");
        return NULL;
    }
    check_program(p);
    return p;
}

/* The text of the root file after an edit. Returns an error message, or NULL.
 * Sets *touched to the declaration that was edited, if there is one. */
const char *splice(Program *p, EditKind kind, const char *id, const char *text, const char *expect_hash, Buf *b, Decl **touched) {
    Node n;
    Module *m = p->root;
    if (!find_node(m, id, &n)) return arena_printf("there is no node `%s`", id);
    if (expect_hash) {
        char h[65];
        sha256_hex(m->src + n.start, (size_t)(n.end - n.start), h);
        if (strcmp(h, expect_hash) != 0) return arena_printf("the node has changed: its hash is now %s", h);
    }
    if (kind != EDIT_REPLACE && !n.s && !n.d) return "only statements and declarations can be deleted or inserted next to";
    if (n.s && n.s->as_value && n.s->kind != S_IF && n.s->kind != S_MATCH) return "this is the value of a branch; edit the node `value` in it";
    int from = kind == EDIT_AFTER ? n.end : n.start, to = kind == EDIT_BEFORE ? n.start : n.end;
    buf_putn(b, m->src, (size_t)from);
    if (n.e) {
        Expr *e = parse_expr_fragment(text);
        if (!e) return "the replacement is not a single valid expression";
        /* Parentheses keep the replacement one node; the formatter drops needless ones. */
        bool bare = e->kind == E_TRY;
        buf_printf(b, bare ? "%s" : "(%s)", text);
    } else if (kind != EDIT_DELETE) {
        buf_printf(b, kind == EDIT_REPLACE ? "%s" : "\n%s\n", text);
    }
    buf_puts(b, m->src + to);
    if (!touched) return NULL;
    *touched = NULL;
    for (int i = 0; i < m->decls.n; i++)
        if (m->decls.v[i]->start <= n.start && n.end <= m->decls.v[i]->end) *touched = m->decls.v[i];
    if (n.d && kind != EDIT_REPLACE && kind != EDIT_DELETE) *touched = NULL;
    return NULL;
}

int cmd_edit(const char *path, EditKind kind, const char *id, const char *text, const char *expect_hash,
             bool write, Buf *out) {
    Program *p = open_for_edit(path, out);
    if (!p) return 1;
    Buf b = {0};
    Decl *touched = NULL;
    const char *error = splice(p, kind, id, text, expect_hash, &b, &touched);
    int r = error ? query_error(out, error) : finish_edit(path, p, buf_str(&b), touched, write, out);
    buf_free(&b);
    return r;
}
