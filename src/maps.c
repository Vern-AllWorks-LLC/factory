/* Factory: maps. See maps.h.
 * Copyright (c) 2027 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include "maps.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    int64_t n;
    Value v[2 * MAP_BLOCK];
} Leaf;

typedef struct {
    Value first; /* the first key of the block, which owns it */
    Leaf *block;
} Branch;

struct Tree {
    int64_t n, cap;
    Branch v[];
};

/* ---- entries ---- */

Value *map_entry(const Obj *m, MapPlace at) { return (m->tree ? m->u.tree->v[at.block].block->v : m->u.v) + 2 * at.i; }

Value *map_next(const Obj *m, MapPlace *at) {
    if (!m->tree) return at->i < m->n ? m->u.v + 2 * at->i++ : NULL;
    const struct Tree *t = m->u.tree;
    if (at->block < t->n && at->i == t->v[at->block].block->n) at->block++, at->i = 0;
    return at->block < t->n ? t->v[at->block].block->v + 2 * at->i++ : NULL;
}

/* ---- looking for a key ---- */

/* The first four bytes as a number, which has the order of the texts. */
static uint32_t text_head(const Obj *t) {
    uint32_t head = 0;
    for (int i = 0; i < 4; i++) head = head << 8 | (i < t->n ? (unsigned char)t->u.s[i] : 0);
    return head;
}

static bool same_key(Value a, Value b) {
    if (a.k == V_INT) return a.u.i == b.u.i;
    return a.u.o == b.u.o || (a.u.o->n == b.u.o->n && memcmp(a.u.o->u.s, b.u.o->u.s, (size_t)a.u.o->n) == 0);
}

/* How many of n keys, `stride` bytes apart, are smaller than this one. */
static inline int64_t count_smaller(const void *keys, size_t stride, int64_t n, Value key) {
#define KEY(i) ((const Value *)(const void *)((const char *)keys + (size_t)(i) * stride))
    int64_t lo = 0;
    if (n == 0) return 0;
    if (key.k == V_INT) {
        /* Without a branch, as the processor could not guess it. */
        for (; n > 1; n -= n / 2) lo += (KEY(lo + n / 2)->u.i <= key.u.i) * (n / 2);
        return lo + (KEY(lo)->u.i < key.u.i);
    }
    for (int64_t hi = n; lo < hi;) {
        int64_t mid = lo + (hi - lo) / 2;
        const Value *k = KEY(mid);
        if (k->head != key.head ? k->head < key.head : text_cmp(k->u.o, key.u.o) < 0) lo = mid + 1;
        else hi = mid;
    }
    return lo;
#undef KEY
}

Value *map_find(Interp *in, Obj *m, Value key, MapPlace *at) {
    const struct Tree *t = m->tree ? m->u.tree : NULL;
    /* Who reads a key often writes it next, so the last place is tried first. */
    uint64_t last = (uint64_t)m->last;
    *at = t ? (MapPlace){(int64_t)(last / MAP_BLOCK), (int64_t)(last % MAP_BLOCK)} : (MapPlace){0, m->last};
    if (t ? at->block < t->n && at->i < t->v[at->block].block->n : m->last < m->n) {
        Value *e = (t ? t->v[at->block].block->v : m->u.v) + 2 * at->i;
        if (same_key(*e, key)) return e;
    }
    if (key.k == V_OBJ) key.head = text_head(key.u.o);
    *at = (MapPlace){0, 0};
    Value *v = m->u.v;
    int64_t n = m->n;
    if (t) {
        int64_t b = count_smaller(t->v, sizeof *t->v, t->n, key);
        /* The block that begins with the key, or the one before. */
        if (b == t->n || (b > 0 && !same_key(t->v[b].first, key))) b--;
        at->block = b;
        v = t->v[b].block->v;
        n = t->v[b].block->n;
    }
    at->i = count_smaller(v, 2 * sizeof *v, n, key);
    if (at->i < n && same_key(v[2 * at->i], key)) {
        m->last = t ? at->block * MAP_BLOCK + at->i : at->i;
        return v + 2 * at->i;
    }
    charge(in, 1);
    return NULL;
}

/* ---- changing ---- */

static void put_at(Interp *in, Value *v, int64_t n, int64_t i, Value key, Value val) {
    charge(in, (uint64_t)(n - i) / 16);
    memmove(v + 2 * i + 2, v + 2 * i, (size_t)(n - i) * 2 * sizeof *v);
    v[2 * i] = key;
    v[2 * i + 1] = val;
}

/* A new, empty block in front of block b. */
static Leaf *add_block(Interp *in, Obj *m, int64_t b) {
    struct Tree *t = m->u.tree;
    take_mem(in, sizeof(Leaf) + (t->n == t->cap ? (size_t)t->cap * sizeof *t->v : 0)); /* may not return */
    if (t->n == t->cap) {
        t->cap *= 2;
        m->u.tree = t = xrealloc(t, sizeof *t + (size_t)t->cap * sizeof *t->v);
    }
    memmove(t->v + b + 1, t->v + b, (size_t)(t->n - b) * sizeof *t->v);
    t->n++;
    Leaf *new = xmalloc(sizeof *new);
    new->n = 0;
    t->v[b] = (Branch){.block = new};
    return new;
}

/* A map that gets too large for one array. Its blocks begin half full. */
static void plant(Interp *in, Obj *m) {
    enum { HALF = MAP_BLOCK / 2, BLOCKS = MAP_FLAT / HALF };
    struct Tree *t;
    take_mem(in, sizeof *t + 2 * BLOCKS * sizeof *t->v + BLOCKS * sizeof(Leaf));
    t = xmalloc(sizeof *t + 2 * BLOCKS * sizeof *t->v);
    *t = (struct Tree){.n = BLOCKS, .cap = 2 * BLOCKS};
    for (int b = 0; b < BLOCKS; b++) {
        Leaf *leaf = xmalloc(sizeof *leaf);
        leaf->n = HALF;
        memcpy(leaf->v, m->u.v + b * 2 * HALF, 2 * HALF * sizeof(Value));
        t->v[b] = (Branch){leaf->v[0], leaf};
    }
    in->mem -= (size_t)m->cap * 2 * sizeof(Value);
    free(m->u.v);
    m->u.tree = t;
    m->tree = true;
    m->cap = 0;
}

static void insert(Interp *in, Obj *m, MapPlace at, Value key, Value val) {
    if (key.k == V_OBJ) key.head = text_head(key.u.o);
    if (!m->tree && m->n < MAP_FLAT) {
        obj_reserve(in, m, m->n + 1);
        put_at(in, m->u.v, m->n, at.i, key, val);
        m->last = at.i;
    } else {
        if (!m->tree) {
            plant(in, m);
            at.block = at.i < MAP_FLAT ? at.i / (MAP_BLOCK / 2) : MAP_FLAT / (MAP_BLOCK / 2) - 1;
            at.i -= at.block * (MAP_BLOCK / 2);
        }
        Leaf *block = m->u.tree->v[at.block].block;
        if (block->n == MAP_BLOCK && at.i == MAP_BLOCK && at.block == m->u.tree->n - 1) {
            /* Keys that arrive in order fill their blocks. */
            block = add_block(in, m, ++at.block);
            at.i = 0;
        } else if (block->n == MAP_BLOCK) {
            Leaf *upper = add_block(in, m, at.block + 1);
            upper->n = block->n = MAP_BLOCK / 2;
            memcpy(upper->v, block->v + 2 * block->n, sizeof block->v / 2);
            m->u.tree->v[at.block + 1].first = upper->v[0];
            if (at.i > MAP_BLOCK / 2) block = upper, at.block++, at.i -= MAP_BLOCK / 2;
        }
        put_at(in, block->v, block->n, at.i, key, val);
        block->n++;
        m->u.tree->v[at.block].first = block->v[0];
        m->last = at.block * MAP_BLOCK + at.i;
    }
    m->n++;
}

void map_append(Interp *in, Obj *m, Value key, Value val) {
    MapPlace end = {0, m->n};
    if (m->tree) end.block = m->u.tree->n - 1, end.i = m->u.tree->v[end.block].block->n;
    insert(in, m, end, key, val);
}

void map_put(Interp *in, Obj *m, Value key, Value val) {
    MapPlace at;
    Value *e = map_find(in, m, key, &at);
    if (!e) {
        insert(in, m, at, key, val);
        return;
    }
    Value old = e[1];
    e[1] = val;
    decref(in, old);
    decref(in, key);
}

static void drop_block(Interp *in, struct Tree *t, int64_t b) {
    free(t->v[b].block);
    in->mem -= sizeof(Leaf);
    t->n--;
    memmove(t->v + b, t->v + b + 1, (size_t)(t->n - b) * sizeof *t->v);
}

/* A small map is an array again. */
static void flatten(Interp *in, Obj *m) {
    Obj flat = {.kind = O_MAP};
    obj_reserve(in, &flat, m->n);
    MapPlace at = {0, 0};
    for (Value *e; (e = map_next(m, &at)); flat.n++) memcpy(flat.u.v + 2 * flat.n, e, 2 * sizeof *e);
    in->mem -= tree_size(m);
    tree_free(m);
    m->tree = false;
    m->cap = flat.cap;
    m->u.v = flat.u.v;
}

void map_cut(Interp *in, Obj *m, MapPlace at) {
    Leaf *block = m->tree ? m->u.tree->v[at.block].block : NULL;
    int64_t n = block ? block->n : m->n;
    Value *v = block ? block->v : m->u.v;
    memmove(v + 2 * at.i, v + 2 * at.i + 2, (size_t)(n - at.i - 1) * 2 * sizeof *v);
    m->n--;
    if (block) {
        struct Tree *t = m->u.tree;
        block->n--;
        Leaf *next = at.block + 1 < t->n ? t->v[at.block + 1].block : NULL;
        if (next && block->n + next->n <= MAP_BLOCK / 2) {
            memcpy(block->v + 2 * block->n, next->v, (size_t)next->n * 2 * sizeof *v);
            block->n += next->n;
            drop_block(in, t, at.block + 1);
        }
        if (block->n) t->v[at.block].first = block->v[0];
        else drop_block(in, t, at.block);
        if (m->n <= MAP_FLAT / 4) flatten(in, m);
    }
    charge(in, (uint64_t)(n - at.i) / 16);
}

/* ---- whole trees ---- */

size_t tree_size(const Obj *m) {
    const struct Tree *t = m->u.tree;
    return sizeof *t + (size_t)t->cap * sizeof *t->v + (size_t)t->n * sizeof(Leaf);
}

void tree_copy(Interp *in, Obj *to, const Obj *from) {
    const struct Tree *t = from->u.tree;
    take_mem(in, tree_size(from));
    struct Tree *copy = xmalloc(sizeof *t + (size_t)t->cap * sizeof *t->v);
    memcpy(copy, t, sizeof *t + (size_t)t->n * sizeof *t->v);
    for (int64_t b = 0; b < t->n; b++) {
        Leaf *block = copy->v[b].block = xmalloc(sizeof *block);
        *block = *t->v[b].block;
        for (int64_t i = 0; i < 2 * block->n; i++) incref(block->v[i]);
    }
    to->u.tree = copy;
    to->tree = true;
    to->n = from->n;
    to->last = from->last;
}

void tree_free(Obj *m) {
    for (int64_t b = 0; b < m->u.tree->n; b++) free(m->u.tree->v[b].block);
    free(m->u.tree);
}
