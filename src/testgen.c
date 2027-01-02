/* Factory: tests, generated inputs and counterexamples.
 *
 * Inputs are drawn from their types, seeded so that every run is the same.
 * Counterexamples are then reduced by retrying simpler values.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include "testgen.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "maps.h"
#include "query.h"

#define CASE_STEPS 10000000u
#define CASE_MEM ((size_t)128 << 20)
#define MAX_PARAMS 16

typedef struct {
    Interp *in;
    uint64_t rng;
    /* Literals of the code under test make good inputs: they sit near its boundaries. */
    VEC(int64_t) ints;
    VEC(Expr *) texts;
    int size;
} Gen;

static uint64_t pick(Gen *g, uint64_t n) { return next_random(&g->rng) % n; }

static void harvest(void *ctx, Node *n) {
    Gen *g = ctx;
    if (!n->e) return;
    if (n->e->kind == E_INT) vec_push(g->ints, n->e->ival);
    if (n->e->kind == E_TEXT) vec_push(g->texts, n->e);
}

static int64_t gen_int(Gen *g) {
    static const int64_t edges[] = {0, 1, -1, 2, INT64_MAX, INT64_MIN, INT64_MAX - 1, INT64_MIN + 1};
    uint64_t roll = pick(g, 10);
    int64_t v;
    if (roll < 4) return (int64_t)pick(g, (uint64_t)g->size * 2 + 1) - g->size;
    if (roll == 4) return edges[pick(g, sizeof edges / sizeof *edges)];
    if (roll < 7 && g->ints.n)
        return add_i64(g->ints.v[pick(g, (uint64_t)g->ints.n)], (int64_t)pick(g, 3) - 1, &v) ? v : 0;
    if (roll < 9 && g->ints.n) {
        int64_t a = g->ints.v[pick(g, (uint64_t)g->ints.n)], b = g->ints.v[pick(g, (uint64_t)g->ints.n)];
        if (a > b) v = a, a = b, b = v;
        uint64_t span = (uint64_t)b - (uint64_t)a;
        return span == UINT64_MAX ? a : (int64_t)((uint64_t)a + pick(g, span + 1));
    }
    return (int64_t)(next_random(&g->rng) >> pick(g, 63)) * (pick(g, 2) ? 1 : -1);
}

static Value gen_text(Gen *g) {
    static const char *const parts[] = {"a", "b", "c", "x", "A", "Z", "0", "1", "9", " ", "_", "-", ".", ",",
                                        ":", "/", "\"", "\\", "\n", "\t", "\xc3\xa9", "\xe6\x97\xa5",
                                        "\xf0\x9f\x99\x82"};
    if (g->texts.n && pick(g, 5) == 0) {
        Expr *e = g->texts.v[pick(g, (uint64_t)g->texts.n)];
        return new_text(g->in, e->text, (size_t)e->text_len);
    }
    Buf b = {0};
    for (uint64_t n = pick(g, (uint64_t)g->size + 1); n > 0; n--)
        buf_puts(&b, parts[pick(g, sizeof parts / sizeof *parts)]);
    Value v = new_text(g->in, buf_str(&b), b.len);
    buf_free(&b);
    return v;
}

typedef struct {
    Decl *d;
    Value v;
    bool ok;
} Holds;

static void run_holds(Interp *in, void *arg) {
    Holds *h = arg;
    h->ok = refinement_holds(in, h->d, h->v);
}

static bool holds(Interp *in, Decl *d, Value v) {
    Holds h = {d, v, false};
    in->steps = 0;
    return interp_protect(in, run_holds, &h) && h.ok;
}

static bool gen(Gen *g, Type *t, int depth, Value *out);

static bool gen_fields(Gen *g, Params *ps, int tag, int depth, Value *out) {
    *out = new_agg(g->in, tag, ps->n);
    for (int i = 0; i < ps->n; i++)
        if (!gen(g, ps->v[i].te->type, depth, &out->u.o->u.v[i])) return false;
    return true;
}

/* Returns false if no value that satisfies a refinement was found. */
static bool gen(Gen *g, Type *t, int depth, Value *out) {
    Interp *in = g->in;
    /* Collections get smaller as they nest, so recursive types end. */
    uint64_t width = depth > 5 ? 0 : (uint64_t)(g->size >> depth) + (depth < 3);
    Value v = v_unit();
    *out = v;
    switch (t->kind) {
    case TY_BOOL: return *out = v_bool(pick(g, 2)), true;
    case TY_INT: return *out = v_int(gen_int(g)), true;
    case TY_FLOAT: {
        static const double some[] = {0, 1, -1, 0.5, 0.1, 1e-9, 1e9, -2.5};
        *out = pick(g, 3) ? v_float(((double)pick(g, 4001) - 2000) / (double)(1 << pick(g, 5)))
                          : v_float(some[pick(g, 8)]);
        return true;
    }
    case TY_TEXT: return *out = gen_text(g), true;
    case TY_BYTES: {
        char data[64] = {0};
        size_t n = pick(g, (uint64_t)(g->size < 63 ? g->size : 63) + 1);
        for (size_t i = 0; i < n; i++) data[i] = (char)(pick(g, 3) ? 'a' + (int)pick(g, 4) : (int)pick(g, 256));
        return *out = new_bytes(in, data, n), true;
    }
    case TY_LIST:
        *out = new_list(in, 0);
        for (uint64_t n = pick(g, width + 1); n > 0; n--) {
            if (!gen(g, t->a, depth + 1, &v)) return false;
            list_push(in, out->u.o, v);
        }
        return true;
    case TY_MAP:
        *out = new_map(in);
        for (uint64_t n = pick(g, width + 1); n > 0; n--) {
            Value k;
            if (!gen(g, t->a, depth + 1, &k) || !gen(g, t->b, depth + 1, &v)) return false;
            map_put(in, out->u.o, k, v);
        }
        return true;
    case TY_OPTION:
        if (depth > 5 || pick(g, 4) == 0) return *out = v_tag(0), true;
        if (!gen(g, t->a, depth + 1, &v)) return false;
        return *out = v_some(in, v), true;
    case TY_RESULT: {
        int tag = (int)pick(g, 2);
        if (!gen(g, tag ? t->b : t->a, depth + 1, &v)) return false;
        *out = new_agg(in, tag, 1);
        out->u.o->u.v[0] = v;
        return true;
    }
    case TY_NAMED: {
        Decl *d = t->decl;
        if (d->kind == D_RECORD) return gen_fields(g, &d->params, 0, depth + 1, out);
        if (d->kind == D_ENUM) {
            int tag = (int)pick(g, (uint64_t)d->variants.n);
            if (depth > 3)
                for (int i = 0; i < d->variants.n; i++) {
                    int a = fields_depth(&d->variants.v[i].fields), b = fields_depth(&d->variants.v[tag].fields);
                    if (a < b) tag = i;
                }
            return gen_fields(g, &d->variants.v[tag].fields, tag, depth + 1, out);
        }
        for (int tries = 0; tries < 300; tries++) {
            if (!gen(g, d->te->type, depth, &v)) return false;
            if (holds(in, d, v)) return *out = v, true;
            decref(in, v);
        }
        return false;
    }
    default: return true;
    }
}

/* ---- reducing ---- */

typedef VEC(Value) Values;

static Value with_item(Interp *in, Obj *o, int64_t at, Value item) {
    Value r = o->kind == O_AGG ? new_agg(in, o->tag, (int)o->n) : new_items(in, o->kind, o->n);
    for (int64_t i = 0; i < o->n; i++) list_put(r.u.o, i, i == at ? item : incref(list_item(o, i)));
    return r;
}

static Value without_items(Interp *in, Obj *o, int64_t from, int64_t to) {
    Value r = new_list(in, 0);
    for (int64_t i = 0; i < o->n; i++)
        if (i < from || i >= to) list_push(in, r.u.o, incref(list_item(o, i)));
    return r;
}

static void simpler(Interp *in, Type *t, Value v, Values *out, int depth);

static void simpler_items(Interp *in, Obj *o, Type *(*type_of)(void *, int64_t), void *ctx, Values *out, int depth) {
    for (int64_t i = 0; i < o->n && i < 20; i++) {
        Values inner = {0};
        simpler(in, type_of(ctx, i), list_item(o, i), &inner, depth + 1);
        for (int j = 0; j < inner.n; j++) vec_push(*out, with_item(in, o, i, inner.v[j]));
        free(inner.v);
    }
}

static Type *same_type(void *ctx, int64_t i) { return (void)i, ctx; }
static Type *field_type(void *ctx, int64_t i) { return ((Params *)ctx)->v[i].te->type; }

/* Candidates that are simpler than v, simplest first. */
static void simpler(Interp *in, Type *t, Value v, Values *out, int depth) {
    if (depth > 6 || out->n > 400) return;
    switch (t->kind) {
    case TY_BOOL:
        if (v.u.i) vec_push(*out, v_bool(false));
        break;
    case TY_INT: {
        int64_t n = v.u.i;
        if (n == 0) break;
        vec_push(*out, v_int(0));
        if (n < 0 && n != INT64_MIN) vec_push(*out, v_int(-n));
        for (int64_t d = n / 2; d != 0; d /= 2) vec_push(*out, v_int(n - d));
        vec_push(*out, v_int(n > 0 ? n - 1 : n + 1));
        break;
    }
    case TY_FLOAT:
        if (v.u.f == 0) break;
        vec_push(*out, v_float(0));
        if (v.u.f != trunc(v.u.f)) vec_push(*out, v_float(trunc(v.u.f)));
        else if (fabs(v.u.f) > 1) vec_push(*out, v_float(trunc(v.u.f / 2)));
        break;
    case TY_TEXT: {
        Obj *o = v.u.o;
        if (o->n == 0) break;
        vec_push(*out, new_text(in, "", 0));
        for (int64_t i = 0, k; i < o->n && i < 40; i += k) {
            uint32_t cp;
            k = utf8_decode((unsigned char *)o->u.s + i, (size_t)(o->n - i), &cp);
            Buf b = {0};
            buf_putn(&b, o->u.s, (size_t)i);
            buf_putn(&b, o->u.s + i + k, (size_t)(o->n - i - k));
            vec_push(*out, new_text(in, buf_str(&b), b.len));
            if (cp != 'a') {
                b.len = (size_t)i;
                buf_putc(&b, 'a');
                buf_putn(&b, o->u.s + i + k, (size_t)(o->n - i - k));
                vec_push(*out, new_text(in, buf_str(&b), b.len));
            }
            buf_free(&b);
        }
        break;
    }
    case TY_BYTES: {
        Obj *o = v.u.o;
        if (o->n == 0) break;
        vec_push(*out, new_bytes(in, "", 0));
        vec_push(*out, new_bytes(in, o->u.s, (size_t)o->n / 2));
        vec_push(*out, new_bytes(in, o->u.s + 1, (size_t)o->n - 1));
        vec_push(*out, new_bytes(in, o->u.s, (size_t)o->n - 1));
        break;
    }
    case TY_LIST: {
        Obj *o = v.u.o;
        if (o->n == 0) break;
        vec_push(*out, new_list(in, 0));
        if (o->n > 3) {
            vec_push(*out, without_items(in, o, 0, o->n / 2));
            vec_push(*out, without_items(in, o, o->n / 2, o->n));
        }
        for (int64_t i = 0; i < o->n && i < 20; i++) vec_push(*out, without_items(in, o, i, i + 1));
        simpler_items(in, o, same_type, t->a, out, depth);
        break;
    }
    case TY_MAP: {
        Obj *o = v.u.o;
        for (int64_t skip = 0; skip < o->n && skip < 20; skip++) {
            Value m = new_map(in);
            MapPlace at = {0, 0};
            Value *e;
            for (int64_t i = 0; (e = map_next(o, &at)); i++)
                if (i != skip) map_put(in, m.u.o, incref(e[0]), incref(e[1]));
            vec_push(*out, m);
        }
        break;
    }
    case TY_OPTION:
        if (value_tag(v) == 0) break;
        vec_push(*out, v_tag(0));
        simpler_items(in, v.u.o, same_type, t->a, out, depth);
        break;
    case TY_RESULT: simpler_items(in, v.u.o, same_type, value_tag(v) ? t->b : t->a, out, depth); break;
    case TY_NAMED: {
        Decl *d = t->decl;
        if (d->kind == D_REFINE) {
            Values base = {0};
            simpler(in, d->te->type, v, &base, depth);
            for (int i = 0; i < base.n; i++)
                if (holds(in, d, base.v[i])) vec_push(*out, base.v[i]);
            free(base.v);
            break;
        }
        if (d->kind == D_ENUM) {
            int tag = value_tag(v);
            for (int i = 0; i < d->variants.n; i++)
                if (d->variants.v[i].fields.n == 0 && (i < tag || v.k == V_OBJ)) vec_push(*out, v_tag(i));
            if (v.k != V_OBJ) break;
            Params *ps = &d->variants.v[tag].fields;
            for (int i = 0; i < ps->n; i++)
                if (ps->v[i].te->type == t) vec_push(*out, incref(variant_field(v, i)));
            simpler_items(in, v.u.o, field_type, ps, out, depth);
        } else if (v.k == V_OBJ) {
            simpler_items(in, v.u.o, field_type, &d->params, out, depth);
        }
        break;
    }
    default: break;
    }
}

/* ---- running ---- */

typedef struct {
    Decl *d;
    Value args[MAX_PARAMS];
    bool skipped;
} Case;

static void run_case(Interp *in, void *arg) {
    Case *c = arg;
    Value args[MAX_PARAMS];
    if (!requires_hold(in, c->d, c->args)) {
        c->skipped = true;
        return;
    }
    for (int i = 0; i < c->d->params.n; i++) args[i] = incref(c->args[i]);
    decref(in, call_function(in, c->d, args, NULL));
}

/* Returns false on a fault, which is then in in->fault. */
static bool attempt(Interp *in, Case *c) {
    in->steps = 0;
    c->skipped = false;
    return interp_protect(in, run_case, c);
}

typedef struct {
    Type *t;
    Value v;
    Values out;
} Simpler;

static void run_simpler(Interp *in, void *arg) {
    Simpler *s = arg;
    simpler(in, s->t, s->v, &s->out, 0);
}

/* Making values costs steps and memory too, and the run before may have used
 * them up. After a fault the values made so far are gone, so there are none. */
static Values simpler_values(Interp *in, Type *t, Value v) {
    Simpler s = {.t = t, .v = v};
    in->steps = 0;
    if (!interp_protect(in, run_simpler, &s)) s.out.n = 0;
    return s.out;
}

static void reduce(Interp *in, Case *c, Fault *f) {
    int budget = 3000;
    uint64_t steps = 20 * (uint64_t)CASE_STEPS; /* a counterexample soon beats a smaller one late */
    for (bool progress = true; progress && budget > 0;) {
        progress = false;
        for (int p = 0; p < c->d->params.n && budget > 0; p++) {
            Values cand = simpler_values(in, c->d->params.v[p].te->type, c->args[p]);
            Value old = c->args[p];
            for (int i = 0; i < cand.n && budget-- > 0; i++) {
                c->args[p] = cand.v[i];
                bool passed = attempt(in, c);
                steps -= in->steps < steps ? in->steps : steps;
                if (!steps) budget = 0;
                if (!passed && strcmp(in->fault.kind, f->kind) == 0) {
                    *f = in->fault;
                    progress = true;
                    break;
                }
                c->args[p] = old;
            }
            free(cand.v);
        }
    }
}

static const char *show_arguments(Case *c) {
    Buf b = {0};
    buf_putc(&b, '{');
    for (int i = 0; i < c->d->params.n; i++) {
        Buf v = {0};
        show_value(&v, c->args[i], c->d->params.v[i].te->type, 2000);
        if (i) buf_putc(&b, ',');
        json_cstr(&b, c->d->params.v[i].name);
        buf_putc(&b, ':');
        json_str(&b, buf_str(&v), v.len);
        buf_free(&v);
    }
    buf_putc(&b, '}');
    const char *s = arena_strn(buf_str(&b), b.len);
    buf_free(&b);
    return s;
}

typedef struct {
    const char *kind, *status;
    int cases;
    Fault fault;
    const char *counterexample; /* JSON object */
} Outcome;

typedef struct {
    Gen *g;
    Case *c;
    bool ok;
} GenArgs;

static void run_gen(Interp *in, void *arg) {
    GenArgs *a = arg;
    (void)in;
    a->ok = true;
    for (int i = 0; i < a->c->d->params.n && a->ok; i++)
        a->ok = gen(a->g, a->c->d->params.v[i].te->type, 0, &a->c->args[i]);
}

static Outcome run_one(Interp *in, Gen *g, Decl *d, int cases, uint64_t seed) {
    Outcome o = {.kind = d->kind == D_FN ? "contract" : d->params.n ? "property" : "test", .status = "pass"};
    /* Each test has its own stream, so adding one does not disturb the others. */
    char hex[65];
    sha256_hex(d->name, strlen(d->name), hex);
    g->rng = seed ^ strtoull(arena_strn(hex, 15), NULL, 16);
    int wanted = d->params.n ? cases : 1, tries = 0;
    Case c = {.d = d};
    while (o.cases < wanted && tries++ < wanted * 20) {
        interp_reset(in);
        g->size = 1 + o.cases * 20 / wanted;
        GenArgs ga = {g, &c, false};
        if (!interp_protect(in, run_gen, &ga) || !ga.ok) continue;
        if (attempt(in, &c)) {
            o.cases += !c.skipped;
            continue;
        }
        o.cases++;
        o.status = "fail";
        o.fault = in->fault;
        reduce(in, &c, &o.fault);
        o.counterexample = d->params.n ? show_arguments(&c) : NULL;
        break;
    }
    if (o.cases == 0) o.status = "inconclusive";
    interp_reset(in);
    return o;
}

static bool testable(Decl *d) {
    if (d->kind == D_TEST) return d->params.n <= MAX_PARAMS;
    if (d->tparams.n && !d->sample) return false;
    if (d->kind != D_FN || d->params.n == 0 || d->params.n > MAX_PARAMS) return false;
    bool ensures = false;
    for (int i = 0; i < d->contracts.n; i++) ensures |= d->contracts.v[i].ensures;
    for (int i = 0; i < d->params.n; i++)
        if (d->params.v[i].te->type->kind == TY_CAP) return false;
    return ensures;
}

const char *refute_by_running(Program *p, Decl *d) {
    if (d->tparams.n) d = d->sample;
    if (!d || d->params.n > MAX_PARAMS) return NULL;
    for (int i = 0; i < d->params.n; i++)
        if (d->params.v[i].te->type->kind == TY_CAP) return NULL;
    Interp in;
    interp_init(&in, p, NULL);
    in.max_steps = 100000;
    in.max_mem = (size_t)16 << 20;
    Gen g = {.in = &in, .rng = 1};
    Decl **deps;
    int n = closure(decl_origin(d), &deps);
    for (int i = 0; i < n; i++) visit_decl_nodes(deps[i], harvest, &g);
    free(deps);
    const char *found = NULL;
    Case c = {.d = d};
    int cases = d->params.n ? 60 : 1, slow = 0;
    for (int i = 0; i < cases && !found && slow < 5; i++) {
        interp_reset(&in);
        g.size = 1 + i * 20 / cases;
        GenArgs ga = {&g, &c, false};
        if (!interp_protect(&in, run_gen, &ga) || !ga.ok || attempt(&in, &c)) continue;
        const char *k = in.fault.kind;
        if (strcmp(k, "step_limit") == 0 || strcmp(k, "memory_limit") == 0 || strcmp(k, "call_depth") == 0) slow++;
        else found = show_arguments(&c);
    }
    free(g.ints.v);
    free(g.texts.v);
    interp_free(&in);
    return found;
}

int run_tests(Program *p, int cases, uint64_t seed, Cache *cache, bool json, Buf *out) {
    Interp in;
    interp_init(&in, p, NULL);
    in.max_steps = CASE_STEPS;
    in.max_mem = CASE_MEM;
    Gen g = {.in = &in};
    int counts[3] = {0};
    Buf list = {0};
    for (int i = 0; i < p->root->decls.n; i++) {
        Decl *d = p->root->decls.v[i];
        if (!testable(d)) continue;
        char key[65];
        cache_key(d, arena_printf("test %d %llu", cases, (unsigned long long)seed), key);
        if (cache_has(cache, key)) {
            counts[0]++;
            if (!json) {
                buf_printf(out, "%-12s %s (unchanged)\n", "pass", d->name);
            } else {
                buf_puts(&list, list.len ? ",{\"name\":" : "{\"name\":");
                json_cstr(&list, d->name);
                buf_puts(&list, ",\"status\":\"pass\",\"cached\":true}");
            }
            continue;
        }
        /* Only what the test depends on may influence it, or the cache would be wrong. */
        g.ints.n = g.texts.n = 0;
        Decl **deps;
        int ndeps = closure(d, &deps);
        for (int j = 0; j < ndeps; j++) visit_decl_nodes(deps[j], harvest, &g);
        free(deps);
        Outcome o = run_one(&in, &g, d->tparams.n ? d->sample : d, cases, seed);
        bool pass = strcmp(o.status, "pass") == 0, fail = strcmp(o.status, "fail") == 0;
        counts[pass ? 0 : fail ? 1 : 2]++;
        if (pass) cache_add(cache, key);
        if (!json) {
            buf_printf(out, "%-12s %s %s (%d case%s)\n", o.status, o.kind, d->name, o.cases, o.cases == 1 ? "" : "s");
            if (o.counterexample) buf_printf(out, "    counterexample: %s\n", o.counterexample);
            if (fail) buf_puts(out, "    "), fault_text(out, &o.fault);
            if (!pass && !fail) buf_puts(out, "    no generated input satisfied the conditions\n");
            continue;
        }
        buf_puts(&list, list.len ? ",{\"name\":" : "{\"name\":");
        json_cstr(&list, d->name);
        buf_printf(&list, ",\"kind\":\"%s\",\"status\":\"%s\",\"cases\":%d", o.kind, o.status, o.cases);
        if (o.counterexample) buf_printf(&list, ",\"counterexample\":%s", o.counterexample);
        if (fail) {
            buf_puts(&list, ",\"fault\":");
            fault_json(&list, &o.fault);
        }
        buf_putc(&list, '}');
    }
    bool ok = counts[1] == 0 && counts[2] == 0;
    if (json)
        buf_printf(out, "{\"ok\":%s,\"passed\":%d,\"failed\":%d,\"inconclusive\":%d,\"seed\":%llu,\"tests\":[%s]}\n",
                   ok ? "true" : "false", counts[0], counts[1], counts[2], (unsigned long long)seed, buf_str(&list));
    else
        buf_printf(out, "%d passed, %d failed, %d inconclusive\n", counts[0], counts[1], counts[2]);
    buf_free(&list);
    free(g.ints.v);
    free(g.texts.v);
    interp_free(&in);
    return ok ? 0 : 1;
}
