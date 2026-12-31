/* Factory: module loading, name resolution and type, effect and flow checking.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "builtins.h"
#include "interp.h"
#include "json.h"
#include "query.h"
#include "regex.h"
#include "secure.h"

/* ---- types ---- */

const char *const cap_names[CAP_COUNT] = {"Console", "FileRead", "FileWrite", "Env",
                                          "Clock", "Random", "Process", "Net", "Host"};

Type *type_make(TypeKind k, Type *a, Type *b, Decl *d, int cap, const char *name) {
    uintptr_t h = (uintptr_t)k * 31 + (uintptr_t)cap;
    h = h * 1000003u + ((uintptr_t)a >> 4);
    h = h * 1000003u + ((uintptr_t)b >> 4);
    h = h * 1000003u + ((uintptr_t)d >> 4) + ((uintptr_t)name >> 4);
    /* Tasks may make types at run time, when replaying. */
    heap_lock();
    Type **slot = &((Type **)heap_data(HEAP_TYPES, 1024 * sizeof(Type *)))[h % 1024];
    Type *t = *slot;
    while (t && !(t->kind == k && t->a == a && t->b == b && t->decl == d && t->cap == cap && t->name == name))
        t = t->next;
    if (!t) {
        t = arena_root(sizeof *t);
        *t = (Type){.kind = k, .a = a, .b = b, .decl = d, .cap = cap, .name = name, .next = *slot};
        *slot = t;
    }
    heap_unlock();
    return t;
}

static Type *simple(TypeKind k) { return type_make(k, NULL, NULL, NULL, 0, NULL); }
static Type *wrap(TypeKind k, Type *a, Type *b) { return type_make(k, a, b, NULL, 0, NULL); }

#define T_INT_ simple(TY_INT)
#define T_BOOL_ simple(TY_BOOL)
#define T_TEXT_ simple(TY_TEXT)
#define T_FLOAT_ simple(TY_FLOAT)
#define T_UNIT_ simple(TY_UNIT)
#define T_ERR_ simple(TY_ERROR)

const char *type_name(Type *t) {
    switch (t->kind) {
    case TY_ERROR: return "?";
    case TY_UNIT: return "Unit";
    case TY_BOOL: return "Bool";
    case TY_INT: return "Int";
    case TY_FLOAT: return "Float";
    case TY_TEXT: return "Text";
    case TY_BYTES: return "Bytes";
    case TY_LIST: return arena_printf("List<%s>", type_name(t->a));
    case TY_OPTION: return arena_printf("Option<%s>", type_name(t->a));
    case TY_RESULT: return arena_printf("Result<%s, %s>", type_name(t->a), type_name(t->b));
    case TY_MAP: return arena_printf("Map<%s, %s>", type_name(t->a), type_name(t->b));
    case TY_NAMED: {
        Decl *d = t->decl;
        if (!d->tparams.n) return d->name;
        const char *s = arena_printf("%s<%s", d->name, type_name(d->targs[0]));
        for (int i = 1; i < d->tparams.n; i++) s = arena_printf("%s, %s", s, type_name(d->targs[i]));
        return arena_printf("%s>", s);
    }
    case TY_CAP: return cap_names[t->cap];
    case TY_VAR: return t->name;
    }
    return "?";
}

int decl_find_field(Params *ps, const char *name) {
    for (int i = 0; i < ps->n; i++)
        if (ps->v[i].name == name) return i;
    return -1;
}

/* Built-in type names. nargs is the number of type arguments. */
static bool builtin_type(const char *name, TypeKind *k, int *nargs, int *cap) {
    static const struct {
        const char *name;
        TypeKind k;
        int nargs;
    } table[] = {{"Unit", TY_UNIT, 0},     {"Bool", TY_BOOL, 0},     {"Int", TY_INT, 0},
                 {"Float", TY_FLOAT, 0},   {"Text", TY_TEXT, 0}, {"Bytes", TY_BYTES, 0},     {"List", TY_LIST, 1},
                 {"Option", TY_OPTION, 1}, {"Result", TY_RESULT, 2}, {"Map", TY_MAP, 2}};
    *cap = 0;
    for (size_t i = 0; i < sizeof table / sizeof *table; i++)
        if (strcmp(table[i].name, name) == 0) {
            *k = table[i].k;
            *nargs = table[i].nargs;
            return true;
        }
    for (int i = 0; i < CAP_COUNT; i++)
        if (strcmp(cap_names[i], name) == 0) {
            *k = TY_CAP;
            *nargs = 0;
            *cap = i;
            return true;
        }
    return false;
}

/* ---- builtin table ---- */

#define PURE(id, sig, doc) {B_##id, false, sig, doc, NULL, NULL, 0, {0}, {0}, NULL},
#define EFFECT(id, sig, doc) {B_##id, true, sig, doc, NULL, NULL, 0, {0}, {0}, NULL},
static const Builtin builtin_source[B_COUNT] = {BUILTINS(PURE, EFFECT)};
#undef PURE
#undef EFFECT

/* Each program has its own copy, because signatures refer to its types. */
Builtin *builtin_table(void) {
    Builtin *t = heap_data(HEAP_BUILTINS, sizeof builtin_source);
    if (!t[0].sig) memcpy(t, builtin_source, sizeof builtin_source);
    return t;
}

static const char *sig_word(const char **s) {
    const char *p = *s;
    while (*p == ' ') p++;
    const char *q = p;
    while ((*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z') || (*q >= '0' && *q <= '9') || *q == '_')
        q++;
    *s = q;
    return intern(p, (size_t)(q - p));
}

static Type *sig_type(Module *prelude, const char **s) {
    const char *name = sig_word(s);
    TypeKind k;
    int nargs, cap;
    for (int i = 0; i < prelude->decls.n; i++)
        if (prelude->decls.v[i]->name == name) return prelude->decls.v[i]->type;
    if (!builtin_type(name, &k, &nargs, &cap)) return type_make(TY_VAR, NULL, NULL, NULL, 0, name);
    Type *args[2] = {0};
    for (int i = 0; i < nargs; i++) {
        (*s)++; /* `<` or `,` */
        args[i] = sig_type(prelude, s);
    }
    if (nargs) (*s)++; /* `>` */
    return type_make(k, args[0], args[1], NULL, cap, NULL);
}

static void init_builtins(Module *prelude) {
    for (int i = 0; i < B_COUNT; i++) {
        Builtin *b = &builtins[i];
        const char *s = b->sig;
        b->nparams = 0;
        b->ns = sig_word(&s);
        s++;
        b->name = sig_word(&s);
        s++;
        while (*s != ')') {
            if (*s == ',') s++;
            b->param_names[b->nparams] = sig_word(&s);
            s++; /* `:` */
            b->params[b->nparams++] = sig_type(prelude, &s);
        }
        s += 4; /* `) ->` */
        b->result = sig_type(prelude, &s);
    }
}

/* ---- module loading ---- */

_Thread_local const SourceFile *memory_files;
_Thread_local int memory_file_count;
_Thread_local bool memory_files_only;

static bool read_source(const char *path, Buf *out) {
    for (int i = 0; i < memory_file_count; i++)
        if (strcmp(memory_files[i].path, path) == 0) {
            buf_putn(out, memory_files[i].text, memory_files[i].len);
            return true;
        }
    if (memory_files_only) return errno = ENOENT, false;
    return read_file(path, out);
}

static Module *new_module(Program *p, const char *path, const char *src, size_t len) {
    Module *m = arena(sizeof *m);
    m->prog = p;
    m->path = path;
    m->src = arena_strn(src, len);
    m->len = (int)len;
    return m;
}

static const char *join_path(const char *dir, const char *rel) {
    return strcmp(dir, ".") == 0 ? arena_printf("%s", rel) : arena_printf("%s/%s", dir, rel);
}

static const char *dir_of(const char *path) {
    const char *slash = strrchr(path, '/');
    if (!slash) return ".";
    return slash == path ? "/" : arena_strn(path, (size_t)(slash - path));
}

/* Relative, with no empty, `.` or `..` components. */
static bool safe_relative(const char *path) {
    for (const char *p = path;;) {
        size_t n = strcspn(p, "/");
        if (n == 0 || (n == 1 && p[0] == '.') || (n == 2 && p[0] == '.' && p[1] == '.')) return false;
        if (!p[n]) return true;
        p += n + 1;
    }
}

static void load_imports(Module *m) {
    Program *p = m->prog;
    m->state = 1;
    for (int i = 0; i < m->imports.n; i++) {
        Import *im = &m->imports.v[i];
        for (int j = 0; j < i; j++)
            if (m->imports.v[j].alias == im->alias)
                diag(m, SEV_ERROR, "DUPLICATE_NAME", im->start, im->end, "`%s` is already imported",
                     im->alias);
        bool builtin = false;
        for (int j = 0; j < B_COUNT; j++) builtin |= builtins[j].ns == im->alias;
        if (builtin) {
            Buf there = {0};
            bool mine = safe_relative(im->path) && read_source(join_path(dir_of(m->path), im->path), &there);
            buf_free(&there);
            if (!mine) { /* import json from "std/json.fact"; */
                Diag *d = diag(m, SEV_ERROR, "IMPORT_FAILED", im->start, im->end,
                               "`%s` is part of the standard library, which is always there; remove this import", im->alias);
                int end = im->end + (im->end < m->len && m->src[im->end] == '\n');
                diag_fix(d, FIX_MACHINE, im->start, end, "", "remove it");
                continue;
            }
            diag(m, SEV_ERROR, "DUPLICATE_NAME", im->start, im->end, "`%s` is a builtin namespace; choose another alias", im->alias);
        }
        if (!safe_relative(im->path)) {
            diag(m, SEV_ERROR, "IMPORT_FAILED", im->start, im->end,
                 "import path must be relative, without `.` or `..` parts");
            continue;
        }
        const char *path = join_path(dir_of(m->path), im->path);
        Module *found = NULL;
        for (int j = 0; j < p->mods.n; j++)
            if (strcmp(p->mods.v[j]->path, path) == 0) found = p->mods.v[j];
        if (found && found->state == 1) {
            diag(m, SEV_ERROR, "IMPORT_CYCLE", im->start, im->end, "importing `%s` here forms a cycle",
                 im->path);
            continue;
        }
        if (!found) {
            Buf src = {0};
            errno = 0;
            bool ok = read_source(path, &src);
            if (ok && src.len > 16u << 20) ok = false, errno = EFBIG;
            if (!ok) {
                diag(m, SEV_ERROR, "IMPORT_FAILED", im->start, im->end, "cannot read `%s`: %s", path,
                     strerror(errno));
                buf_free(&src);
                continue;
            }
            found = new_module(p, path, buf_str(&src), src.len);
            buf_free(&src);
            keep_push(p->mods, found);
            parse_module(found);
            load_imports(found);
        }
        im = &m->imports.v[i];
        im->mod = found;
        if (im->hash) {
            char hex[65];
            sha256_hex(found->src, (size_t)found->len, hex);
            const char *want = strncmp(im->hash, "sha256:", 7) == 0 ? im->hash + 7 : im->hash;
            if (strcmp(want, hex) != 0) {
                Diag *d = diag(m, SEV_ERROR, "IMPORT_HASH", im->start, im->end,
                               "`%s` does not match its pinned hash", im->path);
                d->expected = im->hash;
                d->actual = arena_printf("sha256:%s", hex);
                diag_fix(d, FIX_SUGGESTION, im->hash_start, im->hash_end,
                         arena_printf(" hash \"sha256:%s\"", hex), "pin the file as it is now, after reviewing it");
            }
        }
    }
    m->state = 2;
    keep_push(p->order, m);
}

Program *load_program(const char *path, const char *override) {
    Buf src = {0};
#ifdef _WIN32
    /* Paths are written with `/` from here on, as imports are. */
    char *plain = arena_strn(path, strlen(path));
    for (char *c = plain; *c; c++)
        if (*c == '\\') *c = '/';
    path = plain;
#endif
    if (override) buf_puts(&src, override);
    else if (!read_source(path, &src)) return NULL;
    if (src.len > 16u << 20) {
        errno = EFBIG;
        return NULL;
    }
    Program *p = arena(sizeof *p);
    p->prelude = new_module(p, "<prelude>", PRELUDE_SOURCE, strlen(PRELUDE_SOURCE));
    p->prelude->state = 2;
    keep_push(p->mods, p->prelude);
    keep_push(p->order, p->prelude);
    parse_module(p->prelude);
    for (int i = 0; i < p->prelude->decls.n; i++) {
        Decl *d = p->prelude->decls.v[i];
        d->type = type_make(TY_NAMED, NULL, NULL, d, 0, NULL);
    }
    init_builtins(p->prelude);
    while (strncmp(path, "./", 2) == 0) path += 2;
    p->root = new_module(p, arena_strn(path, strlen(path)), buf_str(&src), src.len);
    p->root_dir = dir_of(p->root->path);
    buf_free(&src);
    keep_push(p->mods, p->root);
    parse_module(p->root);
    load_imports(p->root);
    return p;
}

/* ---- checker state ---- */

typedef struct {
    const char *name;
    Type *type;
    int slot;
    bool mutable, read, set, is_param;
    bool bound; /* by a loop or a branch, so that `_` can take its place */
    int start, end, stmt_start;
} Local;

typedef struct {
    Program *p;
    Module *m;
    Decl *d;
    VEC(Local) locals;
    Type *given; /* what the branches of `let x: T = match ...` give, and where it goes */
    int given_slot;
    int nslots;
    int loops;
    bool saw_break;
    const char *pure; /* set inside contracts, constants and refinements */
    Decl *env;        /* the declaration whose type parameters are in scope */
    bool in_const;
    Type *ret;
} Checker;

static Diag *err(Checker *c, const char *code, int start, int end, const char *msg) {
    return diag(c->m, SEV_ERROR, code, start, end, "%s", msg);
}

Decl *decl_origin(Decl *d) { return d->generic ? d->generic : d; }

/* 0 = value, 1 = type, 2 = test: separate name spaces. */
static int decl_space(Decl *d) { return d->kind == D_TEST ? 2 : d->kind <= D_REFINE; }

static Decl **index_slot(Module *m, const char *name, int space) {
    size_t i = ((uintptr_t)name >> 4) * 31 + (size_t)space;
    for (;; i++) {
        Decl **s = &m->index[i % (size_t)m->index_size];
        if (!*s || ((*s)->name == name && decl_space(*s) == space)) return s;
    }
}

static void build_index(Module *m) {
    m->index_size = m->decls.n * 2 + 1;
    m->index = arena((size_t)m->index_size * sizeof *m->index);
    for (int i = 0; i < m->decls.n; i++) {
        Decl *d = m->decls.v[i], **s = index_slot(m, d->name, decl_space(d));
        if (*s)
            diag(m, SEV_ERROR, "DUPLICATE_NAME", d->name_start, d->name_end, "`%s` is already declared", d->name);
        else
            *s = d;
    }
}

static Decl *find_decl(Module *m, const char *name, bool types) {
    if (m->index) return *index_slot(m, name, types);
    for (int i = 0; i < m->decls.n; i++) {
        Decl *d = m->decls.v[i];
        if (d->name != name || d->kind == D_TEST) continue;
        bool is_type = d->kind == D_RECORD || d->kind == D_ENUM || d->kind == D_REFINE;
        if (is_type == types) return d;
    }
    return NULL;
}

static Import *find_import(Module *m, const char *alias) {
    for (int i = 0; i < m->imports.n; i++)
        if (m->imports.v[i].alias == alias) return m->imports.v[i].used = true, &m->imports.v[i];
    return NULL;
}

/* Best near-miss, for "did you mean" fixes. */
typedef struct {
    const char *want, *best;
    int dist;
} Near;

static void consider(Near *n, const char *cand) {
    int d = edit_distance(n->want, cand), limit = strlen(n->want) <= 3 ? 1 : 2;
    if (d <= limit && d < n->dist) n->best = cand, n->dist = d;
}

static void suggest(Diag *d, Near *n, int start, int end) {
    if (n->best) diag_fix(d, FIX_SUGGESTION, start, end, n->best, arena_printf("use `%s`", n->best));
}

/* ---- resolving written types ---- */

static Type *resolve_type(Checker *c, TypeExpr *t, bool allow_cap);

static const char *familiar_type(const char *n) {
    static const char *const map[][2] = {
        {"int", "Int"}, {"i64", "Int"}, {"i32", "Int"}, {"Integer", "Int"}, {"usize", "Int"},
        {"str", "Text"}, {"string", "Text"}, {"String", "Text"}, {"bool", "Bool"}, {"Boolean", "Bool"},
        {"float", "Float"}, {"f64", "Float"}, {"Double", "Float"}, {"double", "Float"},
        {"void", "Unit"}, {"Void", "Unit"}, {"Array", "List"}, {"Vec", "List"}, {"list", "List"},
        {"HashMap", "Map"}, {"Dict", "Map"}, {"dict", "Map"}, {"map", "Map"}, {"Maybe", "Option"}};
    for (size_t i = 0; i < sizeof map / sizeof *map; i++)
        if (strcmp(map[i][0], n) == 0) return map[i][1];
    return NULL;
}

static Decl *resolve_type_decl(Checker *c, const char *mod, const char *name, int start, int ns, int ne) {
    Module *m = c->m;
    if (mod) {
        Import *im = find_import(c->m, mod);
        if (!im) {
            diag(c->m, SEV_ERROR, "UNKNOWN_NAME", start, ne, "`%s` is not an imported module", mod);
            return NULL;
        }
        if (!im->mod) return NULL;
        m = im->mod;
    }
    Decl *d = find_decl(m, name, true);
    if (!d && !mod) d = find_decl(c->p->prelude, name, true);
    if (d) return d;
    Diag *e = diag(c->m, SEV_ERROR, "UNKNOWN_TYPE", start, ne, "there is no type named `%s`", name);
    const char *known = mod ? NULL : familiar_type(name);
    if (known) {
        diag_fix(e, FIX_MACHINE, ns, ne, known, arena_printf("use `%s`", known));
        return NULL;
    }
    Near near = {name, NULL, 99};
    for (int i = 0; i < m->decls.n; i++)
        if (m->decls.v[i]->kind <= D_REFINE) consider(&near, m->decls.v[i]->name);
    static const char *const base[] = {"Unit", "Bool", "Int", "Float", "Text", "Bytes", "List", "Option", "Result", "Map"};
    for (size_t i = 0; !mod && i < sizeof base / sizeof *base; i++) consider(&near, base[i]);
    for (int i = 0; !mod && i < CAP_COUNT; i++) consider(&near, cap_names[i]);
    suggest(e, &near, ns, ne);
    return NULL;
}

/* ---- generics ---- */

#define MAX_INSTANCES 2000

static void check_signature(Checker *c, Decl *d);

static bool type_open(Type *t) {
    if (!t) return false;
    if (t->kind == TY_VAR) return true;
    if (t->kind == TY_NAMED) {
        for (int i = 0; i < t->decl->tparams.n; i++)
            if (type_open(t->decl->targs[i])) return true;
        return false;
    }
    return type_open(t->a) || type_open(t->b);
}

/* The copy of a generic declaration for these type arguments; NULL if there
 * are too many. Its signature is resolved here, its body is checked later. */
static Decl *instantiate(Checker *c, Decl *g, Type **targs, int start, int end) {
    Program *p = c->p;
    int n = g->tparams.n;
    for (int i = 0; i < p->instances.n; i++) {
        Decl *d = p->instances.v[i];
        if (d->generic == g && memcmp(d->targs, targs, (size_t)n * sizeof *targs) == 0) return d;
    }
    if (p->instances.n >= MAX_INSTANCES) {
        diag(c->m, SEV_ERROR, "BAD_INSTANCE", start, end, "using `%s` here needs more than %d instances of generics",
             g->name, MAX_INSTANCES);
        return NULL;
    }
    Decl *d = clone_decl(g->pristine);
    d->generic = g;
    d->targs = arena((size_t)n * sizeof *targs);
    memcpy(d->targs, targs, (size_t)n * sizeof *targs);
    for (int i = 0; i < n; i++) d->opaque |= type_open(targs[i]);
    if (d->kind <= D_REFINE) d->type = type_make(TY_NAMED, NULL, NULL, d, 0, NULL);
    keep_push(p->instances, d);
    Checker inner = {.p = p, .m = g->mod, .env = d};
    /* Problems in the generic itself are reported where it is declared. */
    p->mute++;
    check_signature(&inner, d);
    p->mute--;
    return d;
}

static Type *instance_type(Checker *c, Decl *g, Type **targs, int start, int end) {
    if (!g->tparams.n) return g->type;
    Decl *d = instantiate(c, g, targs, start, end);
    return d ? d->type : T_ERR_;
}

static Type *resolve_type(Checker *c, TypeExpr *t, bool allow_cap) {
    TypeKind k;
    int nargs, cap;
    if (t->type) return t->type;
    if (!t->mod && c->env)
        for (int i = 0; i < c->env->tparams.n; i++)
            if (c->env->tparams.v[i] == t->name) {
                if (t->nargs)
                    diag(c->m, SEV_ERROR, "BAD_TYPE", t->start, t->end, "`%s` takes no type arguments", t->name);
                return t->type = c->env->targs[i];
            }
    if (t->mod || !builtin_type(t->name, &k, &nargs, &cap)) {
        Decl *d = resolve_type_decl(c, t->mod, t->name, t->start, t->name_start, t->name_end);
        if (!d) return t->type = T_ERR_;
        if (t->nargs != d->tparams.n) {
            diag(c->m, SEV_ERROR, "BAD_TYPE", t->start, t->end, "`%s` takes %d type argument%s, found %d", t->name,
                 d->tparams.n, d->tparams.n == 1 ? "" : "s", t->nargs);
            return t->type = T_ERR_;
        }
        Type *targs[4];
        for (int i = 0; i < t->nargs; i++) {
            targs[i] = resolve_type(c, t->args[i], false);
            if (targs[i]->kind == TY_ERROR) return t->type = T_ERR_;
        }
        return t->type = instance_type(c, d, targs, t->start, t->end);
    }
    if (t->nargs != nargs) {
        diag(c->m, SEV_ERROR, "BAD_TYPE", t->start, t->end, "`%s` takes %d type argument%s, found %d",
             t->name, nargs, nargs == 1 ? "" : "s", t->nargs);
        return t->type = T_ERR_;
    }
    if (k == TY_CAP && !allow_cap) {
        diag(c->m, SEV_ERROR, "CAPABILITY_ESCAPE", t->start, t->end,
             "`%s` is a capability; it can only be a function parameter or a `let`", t->name);
        return t->type = T_ERR_;
    }
    Type *args[2] = {0};
    for (int i = 0; i < nargs; i++) {
        args[i] = resolve_type(c, t->args[i], false);
        if (args[i]->kind == TY_ERROR) return t->type = T_ERR_;
    }
    if (k == TY_MAP && args[0]->kind != TY_INT && args[0]->kind != TY_TEXT) {
        diag(c->m, SEV_ERROR, "BAD_TYPE", t->args[0]->start, t->args[0]->end,
             "map keys are Int or Text, not %s", type_name(args[0]));
        return t->type = T_ERR_;
    }
    return t->type = type_make(k, args[0], args[1], NULL, cap, NULL);
}

/* ---- locals ---- */

static Local *find_local(Checker *c, const char *name) {
    for (int i = c->locals.n - 1; i >= 0; i--)
        if (c->locals.v[i].name == name) return &c->locals.v[i];
    return NULL;
}

/* Returns the slot, or -1 for `_`. */
static int add_local_at(Checker *c, const char *name, Type *t, int start, int end, int slot) {
    if (strcmp(name, "_") == 0) return -1;
    bool alias = false;
    for (int i = 0; i < c->m->imports.n; i++) alias |= c->m->imports.v[i].alias == name;
    Decl *k = find_decl(c->m, name, false);
    if (find_local(c, name) || alias || (k && k->kind == D_CONST))
        diag(c->m, SEV_ERROR, "DUPLICATE_NAME", start, end,
             "`%s` is already in scope; shadowing is not allowed", name);
    Local l = {.name = name, .type = t, .slot = slot, .start = start, .end = end};
    vec_push(c->locals, l);
    return slot;
}

static int add_local(Checker *c, const char *name, Type *t, int start, int end) {
    int slot = add_local_at(c, name, t, start, end, c->nslots);
    if (slot >= 0) c->nslots++;
    return slot;
}

static void pop_locals(Checker *c, int to) {
    for (int i = c->locals.n - 1; i >= to; i--) {
        Local *l = &c->locals.v[i];
        if (l->name[0] == '_' || l->type->kind == TY_ERROR) continue;
        if (l->is_param) {
            if (!l->read && l->type->kind == TY_CAP)
                diag(c->m, SEV_WARNING, "UNUSED_CAPABILITY", l->start, l->end,
                     "`%s` is never used, so `%s` need not ask for %s", l->name, c->d->name,
                     type_name(l->type));
        } else if (!l->read) {
            Diag *d = diag(c->m, SEV_WARNING, "UNUSED_NAME", l->start, l->end, "`%s` is never read", l->name);
            if (l->bound) diag_fix(d, FIX_MACHINE, l->start, l->end, "_", "write `_`, which stands for a value that is not used");
        } else if (l->mutable && !l->set) {
            Diag *d = diag(c->m, SEV_WARNING, "NEVER_SET", l->start, l->end, "`%s` is never changed",
                           l->name);
            diag_fix(d, FIX_MACHINE, l->stmt_start, l->stmt_start + 3, "let", "use `let`");
        }
    }
    c->locals.n = to;
}

/* ---- expressions ---- */

static Type *check_expr(Checker *c, Expr *e, Type *want);

static Type *mismatch(Checker *c, Expr *e, Type *want, Type *got) {
    if (want->kind == TY_ERROR || got->kind == TY_ERROR) return T_ERR_;
    Diag *d = diag(c->m, SEV_ERROR, "TYPE_MISMATCH", e->start, e->end, "expected %s, found %s",
                   type_name(want), type_name(got));
    d->expected = type_name(want);
    d->actual = type_name(got);
    const char *src = arena_strn(c->m->src + e->start, (size_t)(e->end - e->start));
    const char *text = NULL;
    FixKind kind = FIX_SUGGESTION;
    if (got->kind == TY_NAMED && got->decl->kind == D_REFINE && got->decl->te->type == want) {
        text = e->kind == E_BINARY || e->kind == E_UNARY ? arena_printf("(%s).value", src)
                                                         : arena_printf("%s.value", src);
        kind = FIX_MACHINE;
    } else if (want->kind == TY_NAMED && want->decl->kind == D_REFINE && want->decl->te->type == got) {
        text = arena_printf("%s(%s)", want->decl->name, src);
    } else if (want->kind == TY_OPTION && want->a == got) {
        text = arena_printf("Some(%s)", src);
    } else if (want->kind == TY_RESULT && want->a == got) {
        text = arena_printf("Ok(%s)", src);
    } else if (want->kind == TY_TEXT && got->kind == TY_INT) {
        text = arena_printf("int.to_text(%s)", src);
    } else if (want->kind == TY_BYTES && got->kind == TY_TEXT) {
        text = arena_printf("bytes.from_text(%s)", src);
    } else if (want->kind == TY_TEXT && got->kind == TY_FLOAT) {
        text = arena_printf("float.to_text(%s)", src);
    } else if (want->kind == TY_TEXT && got->kind == TY_BOOL) {
        text = arena_printf("bool.to_text(%s)", src);
    } else if (want->kind == TY_FLOAT && got->kind == TY_INT) {
        text = e->kind == E_INT ? arena_printf("%s.0", src) : arena_printf("int.to_float(%s)", src);
    }
    if (text) diag_fix(d, kind, e->start, e->end, text, arena_printf("write `%s`", text));
    return T_ERR_;
}

/* The type a construction names, without reporting anything. */
static Decl *peek_type_decl(Checker *c, Expr *e) {
    Module *m = c->m;
    if (e->mod) {
        m = NULL;
        for (int i = 0; i < c->m->imports.n; i++)
            if (c->m->imports.v[i].alias == e->mod) m = c->m->imports.v[i].mod;
        if (!m) return NULL;
    }
    return find_decl(m, e->name, true);
}

static bool mentions(Type *t, Type *var) {
    if (!t) return false;
    if (t == var) return true;
    if (t->kind == TY_NAMED) {
        for (int i = 0; i < t->decl->tparams.n; i++)
            if (mentions(t->decl->targs[i], var)) return true;
        return false;
    }
    return mentions(t->a, var) || mentions(t->b, var);
}

/* Expressions whose type depends on where they appear. */
static bool needs_context(Checker *c, Expr *e) {
    if (e->type) return false;
    switch (e->kind) {
    case E_HOLE: return true;
    case E_LIST:
        for (int i = 0; i < e->nargs; i++)
            if (!needs_context(c, e->args[i])) return false;
        return true;
    case E_CONSTRUCT: {
        if (!e->mod && !e->variant) {
            if (strcmp(e->name, "Some") == 0) return e->nargs == 1 && needs_context(c, e->args[0]);
            if (strcmp(e->name, "None") == 0 || strcmp(e->name, "Ok") == 0 || strcmp(e->name, "Err") == 0) return true;
        }
        Decl *d = peek_type_decl(c, e);
        if (!d || !d->tparams.n) return false;
        /* A generic value states its own type if its fields fix every parameter. */
        Params *ps = &d->params;
        for (int i = 0; e->variant && i < d->variants.n; i++)
            if (d->variants.v[i].name == e->variant) ps = &d->variants.v[i].fields;
        for (int i = 0; i < d->tparams.n; i++) {
            bool fixed = d->kind == D_REFINE && e->nargs == 1 && !needs_context(c, e->args[0]);
            for (int j = 0; !fixed && j < e->nargs; j++) {
                int f = e->labels[j] ? decl_find_field(ps, e->labels[j]) : -1;
                fixed = f >= 0 && mentions(ps->v[f].te->type, d->targs[i]) && !needs_context(c, e->args[j]);
            }
            if (!fixed) return true;
        }
        return false;
    }
    case E_CALL:
        return e->mod && ((strcmp(e->mod, "map") == 0 && strcmp(e->name, "empty") == 0) ||
                          (strcmp(e->mod, "json") == 0 && strcmp(e->name, "decode") == 0));
    default: return false;
    }
}

static Type *unknown_type(Checker *c, Expr *e) {
    diag(c->m, SEV_ERROR, "TYPE_UNKNOWN", e->start, e->end,
         "the type of this expression cannot be determined here; bind it with a typed `let`");
    return T_ERR_;
}

static void check_all(Checker *c, Expr *e) {
    for (int i = 0; i < e->nargs; i++)
        if (!needs_context(c, e->args[i])) check_expr(c, e->args[i], NULL);
}

static bool bad_count(Checker *c, Expr *e, const char *what, int want) {
    for (int i = 0; i < e->nargs; i++)
        if (e->labels && e->labels[i]) {
            diag(c->m, SEV_ERROR, "ARGUMENT_COUNT", e->args[i]->start, e->args[i]->end,
                 "arguments of %s are positional; remove the label `%s`", what, e->labels[i]);
            check_all(c, e);
            return true;
        }
    if (e->nargs == want) return false;
    diag(c->m, SEV_ERROR, "ARGUMENT_COUNT", e->start, e->end, "%s takes %d argument%s, found %d", what,
         want, want == 1 ? "" : "s", e->nargs);
    check_all(c, e);
    return true;
}

static bool is_literal(Expr *e) {
    switch (e->kind) {
    case E_INT: case E_FLOAT: case E_BOOL: case E_TEXT: case E_UNIT: return true;
    case E_LIST:
        for (int i = 0; i < e->nargs; i++)
            if (!is_literal(e->args[i])) return false;
        return true;
    default: return false;
    }
}

static void note_static(Checker *c, Expr *e) {
    if (e->decl->opaque || c->p->mute) return;
    for (int i = 0; i < e->nargs; i++)
        if (!is_literal(e->args[i])) return;
    keep_push(c->p->static_calls, e);
    keep_push(c->p->static_mods, c->m);
}

/* ---- generic builtins ---- */

/* Type variables of the callee, and what they stand for in this call. */
typedef struct {
    Type *var, *type;
} Bind;
typedef struct {
    Bind v[4];
    int n;
    Decl *owner; /* whose variables are being solved; NULL for a builtin */
} Binds;

static bool solvable(Type *t, Binds *b) { return t->kind == TY_VAR && t->decl == b->owner; }

static Type *subst(Checker *c, Type *t, Binds *b, bool *complete) {
    if (!t) return NULL;
    if (solvable(t, b)) {
        for (int i = 0; i < b->n; i++)
            if (b->v[i].var == t) return b->v[i].type;
        *complete = false;
        return t;
    }
    if (t->kind == TY_NAMED && t->decl->tparams.n) {
        Type *targs[4];
        bool changed = false;
        for (int i = 0; i < t->decl->tparams.n; i++) {
            targs[i] = subst(c, t->decl->targs[i], b, complete);
            changed |= targs[i] != t->decl->targs[i];
        }
        return changed ? instance_type(c, decl_origin(t->decl), targs, 0, 0) : t;
    }
    if (!t->a) return t;
    Type *x = subst(c, t->a, b, complete), *y = subst(c, t->b, b, complete);
    return wrap(t->kind, x, y);
}

static bool unify(Type *pattern, Type *t, Binds *b) {
    if (t->kind == TY_ERROR) return true;
    if (solvable(pattern, b)) {
        for (int i = 0; i < b->n; i++)
            if (b->v[i].var == pattern) return b->v[i].type == t;
        b->v[b->n++] = (Bind){pattern, t};
        return true;
    }
    if (pattern->kind != t->kind) return false;
    if (t->kind == TY_NAMED && pattern != t) {
        if (!pattern->decl->tparams.n || decl_origin(pattern->decl) != decl_origin(t->decl)) return false;
        for (int i = 0; i < t->decl->tparams.n; i++)
            if (!unify(pattern->decl->targs[i], t->decl->targs[i], b)) return false;
        return true;
    }
    if (t->kind == TY_NAMED) {
        for (int i = 0; i < t->decl->tparams.n; i++)
            if (!unify(pattern->decl->targs[i], t->decl->targs[i], b)) return false;
        return true;
    }
    if (!pattern->a) return pattern == t;
    return unify(pattern->a, t->a, b) && (!pattern->b || unify(pattern->b, t->b, b));
}

static bool holds_cap(Checker *c, Expr *e, Binds *b, const char *what) {
    for (int i = 0; i < b->n; i++)
        if (b->v[i].type->kind == TY_CAP) {
            diag(c->m, SEV_ERROR, "CAPABILITY_ESCAPE", e->start, e->end, "%s cannot hold a capability", what);
            return true;
        }
    return false;
}

/* Check the arguments of a generic call and solve for its type variables.
 * Returns the result type, or the error type. */
static Type *infer_call(Checker *c, Expr *e, const char *full, const char *const *names, Type *const *params,
                        Type *result, Type *want, Binds *binds) {
    if (want && want->kind != TY_ERROR) {
        Binds trial = {.owner = binds->owner};
        if (unify(result, want, &trial)) *binds = trial;
    }
    bool failed = false;
    /* Arguments that state their own type go first and fix the type variables. */
    bool late[16] = {0};
    for (int i = 0; i < e->nargs && i < 16; i++) late[i] = needs_context(c, e->args[i]);
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < e->nargs; i++) {
            if ((i < 16 && late[i]) != (pass == 1)) continue;
            bool complete = true;
            Type *p = subst(c, params[i], binds, &complete);
            if (complete) {
                failed |= check_expr(c, e->args[i], p)->kind == TY_ERROR;
                continue;
            }
            Type *got = check_expr(c, e->args[i], NULL);
            failed |= got->kind == TY_ERROR;
            if (!unify(params[i], got, binds)) {
                diag(c->m, SEV_ERROR, "TYPE_MISMATCH", e->args[i]->start, e->args[i]->end,
                     "argument `%s` of %s must be %s, found %s", names[i], full, type_name(p), type_name(got))
                    ->expected = type_name(p);
                failed = true;
            }
        }
    }
    if (holds_cap(c, e, binds, full)) return T_ERR_;
    bool complete = true;
    Type *r = subst(c, result, binds, &complete);
    if (failed) return complete ? r : T_ERR_;
    return complete ? r : unknown_type(c, e);
}

static Type *check_builtin(Checker *c, Expr *e, Builtin *b, Type *want) {
    e->builtin = b;
    const char *full = arena_printf("%s.%s", b->ns, b->name);
    Binds binds = {0};
    if (bad_count(c, e, full, b->nparams)) return type_open(b->result) ? T_ERR_ : b->result;
    Type *r = infer_call(c, e, full, b->param_names, b->params, b->result, want, &binds);
    if (strcmp(b->ns, "regex") == 0 && e->nargs && e->args[0]->kind == E_TEXT) {
        const char *error;
        int at;
        Regex *pattern = regex_new(e->args[0]->text, (size_t)e->args[0]->text_len, &error, &at);
        if (!pattern)
            diag(c->m, SEV_ERROR, "BAD_PATTERN", e->args[0]->start, e->args[0]->end, "the pattern is malformed at character %d: %s",
                 (int)utf8_count(e->args[0]->text, (size_t)at) + 1, error);
        regex_free(pattern);
    }
    if (r->kind != TY_ERROR && (b->id == B_JSON_ENCODE || b->id == B_JSON_DECODE)) {
        Type *t = b->id == B_JSON_ENCODE ? e->args[0]->type : r->a;
        const char *why = t->kind == TY_ERROR ? NULL : json_unsupported(t);
        if (why)
            diag(c->m, SEV_ERROR, "NOT_SERIALIZABLE", e->start, e->end, "%s has no JSON form: %s", type_name(t), why);
    }
    return r;
}

/* The solved type arguments, in declaration order; false if one is missing. */
static bool solved(Decl *g, Binds *b, Type **targs) {
    for (int i = 0; i < g->tparams.n; i++) {
        targs[i] = NULL;
        for (int j = 0; j < b->n; j++)
            if (b->v[j].var == g->targs[i]) targs[i] = b->v[j].type;
        if (!targs[i]) return false;
    }
    return true;
}

/* ---- calls and constructions ---- */

static Type *unknown_function(Checker *c, Expr *e) {
    check_all(c, e);
    if (!e->mod) {
        Diag *d = diag(c->m, SEV_ERROR, "UNKNOWN_NAME", e->start, e->name_end,
                       "there is no function named `%s`", e->name);
        Near near = {e->name, NULL, 99};
        for (int i = 0; i < c->m->decls.n; i++)
            if (c->m->decls.v[i]->kind == D_FN) consider(&near, c->m->decls.v[i]->name);
        if (near.best) {
            suggest(d, &near, e->name_start, e->name_end);
            return T_ERR_;
        }
        for (int i = 0; i < B_COUNT; i++)
            if (builtins[i].name == e->name) {
                const char *t = arena_printf("%s.%s", builtins[i].ns, builtins[i].name);
                diag_fix(d, FIX_SUGGESTION, e->start, e->name_end, t, arena_printf("use `%s`", t));
            }
        return T_ERR_;
    }
    Buf names = {0};
    Near near = {e->name, NULL, 99};
    for (int i = 0; i < B_COUNT; i++)
        if (builtins[i].ns == e->mod) {
            buf_printf(&names, "%s%s", names.len ? ", " : "", builtins[i].name);
            consider(&near, builtins[i].name);
        }
    if (names.len) {
        Diag *d = diag(c->m, SEV_ERROR, "UNKNOWN_NAME", e->start, e->name_end,
                       "`%s` has no function `%s`; it has: %s", e->mod, e->name, buf_str(&names));
        suggest(d, &near, e->name_start, e->name_end);
    } else if (find_local(c, e->mod)) {
        Type *t = find_local(c, e->mod)->type;
        static const char *const ns[] = {[TY_TEXT] = "text", [TY_BYTES] = "bytes", [TY_LIST] = "list", [TY_MAP] = "map",
                                         [TY_INT] = "int", [TY_FLOAT] = "float", [TY_OPTION] = "option",
                                         [TY_RESULT] = "result", [TY_VAR] = NULL};
        bool exists = false;
        for (int i = 0; ns[t->kind] && i < B_COUNT; i++) exists |= strcmp(builtins[i].ns, ns[t->kind]) == 0 && strcmp(builtins[i].name, e->name) == 0;
        diag(c->m, SEV_ERROR, "NO_METHODS", e->start, e->name_end, "`%s` is a value and has no methods; %s", e->mod,
             exists ? arena_printf("write `%s.%s(%s, ...)`", ns[t->kind], e->name, e->mod) : method_hint(e->name));
    } else {
        diag(c->m, SEV_ERROR, "UNKNOWN_NAME", e->start, e->name_end, "`%s` is not an imported module",
             e->mod);
    }
    buf_free(&names);
    return T_ERR_;
}

static Type *check_call(Checker *c, Expr *e, Type *want) {
    Decl *d = NULL;
    if (e->mod) {
        for (int i = 0; i < B_COUNT; i++)
            if (builtins[i].ns == e->mod && builtins[i].name == e->name)
                return check_builtin(c, e, &builtins[i], want);
        Import *im = find_import(c->m, e->mod);
        if (im) {
            if (!im->mod) return T_ERR_;
            d = find_decl(im->mod, e->name, false);
            if (!d || d->kind != D_FN) {
                check_all(c, e);
                diag(c->m, SEV_ERROR, "UNKNOWN_NAME", e->start, e->name_end,
                     "module `%s` has no function `%s`", e->mod, e->name);
                return T_ERR_;
            }
        }
    } else {
        d = find_decl(c->m, e->name, false);
    }
    if (!d || d->kind != D_FN) return unknown_function(c, e);
    e->decl = d;
    if (c->in_const)
        diag(c->m, SEV_ERROR, "BAD_CONST", e->start, e->end, "constants cannot call `%s`", e->name);
    if (bad_count(c, e, arena_printf("`%s`", e->name), d->params.n)) return d->te->type;
    bool ok = true, has_requires = false;
    if (d->tparams.n) {
        const char **names = arena(((size_t)d->params.n + 1) * sizeof *names);
        Type **types = arena(((size_t)d->params.n + 1) * sizeof *types), *targs[4];
        for (int i = 0; i < d->params.n; i++) names[i] = d->params.v[i].name, types[i] = d->params.v[i].te->type;
        Binds binds = {.owner = d};
        Type *t = infer_call(c, e, arena_printf("`%s`", d->name), names, types, d->te->type, want, &binds);
        if (t->kind == TY_ERROR) return t;
        if (!solved(d, &binds, targs)) {
            diag(c->m, SEV_ERROR, "TYPE_UNKNOWN", e->start, e->end,
                 "the arguments and the expected type do not fix every type parameter of `%s`", d->name);
            return t;
        }
        Decl *inst = instantiate(c, d, targs, e->start, e->end);
        if (!inst) return T_ERR_;
        e->decl = inst;
        if (d->contracts.n) note_static(c, e);
        return t;
    }
    for (int i = 0; i < e->nargs; i++)
        ok &= check_expr(c, e->args[i], d->params.v[i].te->type)->kind != TY_ERROR;
    for (int i = 0; i < d->contracts.n; i++) has_requires |= !d->contracts.v[i].ensures;
    if (ok && has_requires) note_static(c, e);
    return d->te->type;
}

/* Match labelled arguments to declared fields. */
static void check_fields(Checker *c, Expr *e, Params *fields, const char *what) {
    e->order = arena(((size_t)e->nargs + 1) * sizeof *e->order);
    bool *seen = arena((size_t)fields->n + 1);
    bool bad_label = false;
    for (int i = 0; i < e->nargs; i++) {
        Expr *a = e->args[i];
        int f = e->labels[i] ? decl_find_field(fields, e->labels[i]) : -1;
        e->order[i] = f;
        if (f >= 0 && !seen[f]) {
            seen[f] = true;
            check_expr(c, a, fields->v[f].te->type);
            continue;
        }
        bad_label = true;
        if (f >= 0) {
            diag(c->m, SEV_ERROR, "DUPLICATE_NAME", a->start, a->end, "field `%s` is given twice",
                 e->labels[i]);
        } else if (e->labels[i]) {
            diag(c->m, SEV_ERROR, "UNKNOWN_FIELD", a->start, a->end, "%s has no field `%s`", what,
                 e->labels[i]);
        } else {
            Diag *d = diag(c->m, SEV_ERROR, "MISSING_FIELD", a->start, a->end,
                           "fields of %s are written `name: value`", what);
            if (e->nargs == fields->n && i < fields->n)
                diag_fix(d, FIX_SUGGESTION, a->start, a->start, arena_printf("%s: ", fields->v[i].name),
                         arena_printf("label it `%s`", fields->v[i].name));
        }
        if (!needs_context(c, a)) check_expr(c, a, NULL);
    }
    if (bad_label) return;
    Buf missing = {0}, text = {0};
    for (int i = 0; i < fields->n; i++) {
        if (seen[i]) continue;
        buf_printf(&missing, "%s`%s: %s`", missing.len ? ", " : "", fields->v[i].name,
                   type_name(fields->v[i].te->type));
        buf_printf(&text, "%s%s: hole", e->nargs || text.len ? ", " : "", fields->v[i].name);
    }
    if (missing.len) {
        Diag *d = diag(c->m, SEV_ERROR, "MISSING_FIELD", e->start, e->end, "%s is missing %s", what,
                       buf_str(&missing));
        const char *ins = e->has_parens ? buf_str(&text) : arena_printf("(%s)", buf_str(&text));
        int pos = e->has_parens ? e->end - 1 : e->end;
        diag_fix(d, FIX_SUGGESTION, pos, pos, arena_strn(ins, strlen(ins)), "add the missing fields as holes");
    }
    buf_free(&missing);
    buf_free(&text);
}

/* Find the instance of a generic type that a construction builds. */
static Decl *solve_construct(Checker *c, Expr *e, Decl *g, Type *want) {
    Binds binds = {.owner = g};
    if (want && want->kind == TY_NAMED && decl_origin(want->decl) == g) return want->decl;
    Params *ps = &g->params;
    for (int i = 0; e->variant && i < g->variants.n; i++)
        if (g->variants.v[i].name == e->variant) ps = &g->variants.v[i].fields;
    for (int i = 0; i < e->nargs; i++) {
        Type *pattern = NULL;
        if (g->kind == D_REFINE) {
            pattern = g->te->type;
        } else {
            int f = e->labels[i] ? decl_find_field(ps, e->labels[i]) : -1;
            if (f >= 0) pattern = ps->v[f].te->type;
        }
        if (!pattern || !type_open(pattern) || needs_context(c, e->args[i])) continue;
        bool complete = true;
        Type *p = subst(c, pattern, &binds, &complete), *got = check_expr(c, e->args[i], complete ? p : NULL);
        if (got->kind == TY_ERROR) return NULL;
        if (!unify(pattern, got, &binds)) {
            mismatch(c, e->args[i], p, got);
            return NULL;
        }
    }
    if (holds_cap(c, e, &binds, arena_printf("`%s`", g->name))) return NULL;
    Type *targs[4];
    if (!solved(g, &binds, targs)) {
        unknown_type(c, e);
        return NULL;
    }
    return instantiate(c, g, targs, e->start, e->end);
}

static Type *check_construct(Checker *c, Expr *e, Type *want) {
    if (!e->mod && !e->variant) {
        bool some = strcmp(e->name, "Some") == 0, none = strcmp(e->name, "None") == 0;
        bool ok = strcmp(e->name, "Ok") == 0, er = strcmp(e->name, "Err") == 0;
        if (some || none || ok || er) {
            e->kind = E_VARIANT;
            e->index = some || er ? 1 : 0;
            e->order = arena(sizeof *e->order);
            if (bad_count(c, e, arena_printf("`%s`", e->name), none ? 0 : 1)) return T_ERR_;
            TypeKind k = some || none ? TY_OPTION : TY_RESULT;
            if (want && want->kind == k) {
                Type *inner = er ? want->b : want->a;
                if (!none) check_expr(c, e->args[0], inner);
                return want;
            }
            if (want && want->kind != TY_ERROR) {
                if (!none) check_all(c, e);
                Diag *d = diag(c->m, SEV_ERROR, "TYPE_MISMATCH", e->start, e->end,
                               "expected %s, found %s", type_name(want), e->name);
                d->expected = type_name(want);
                d->actual = k == TY_OPTION ? "Option" : "Result";
                return T_ERR_;
            }
            if (some) {
                Type *t = check_expr(c, e->args[0], NULL);
                if (t->kind == TY_CAP) {
                    err(c, "CAPABILITY_ESCAPE", e->start, e->end, "capabilities cannot be stored in an Option");
                    return T_ERR_;
                }
                return t->kind == TY_ERROR ? t : wrap(TY_OPTION, t, NULL);
            }
            return want ? T_ERR_ : unknown_type(c, e);
        }
    }
    Decl *d = resolve_type_decl(c, e->mod, e->name, e->start, e->name_start, e->name_end);
    if (!d) {
        check_all(c, e);
        return T_ERR_;
    }
    e->decl = d;
    if (d->tparams.n) {
        d = solve_construct(c, e, d, want);
        if (!d) return T_ERR_;
        e->decl = d;
    }
    if (e->variant) {
        e->kind = E_VARIANT;
        for (int i = 0; d->kind == D_ENUM && i < d->variants.n; i++)
            if (d->variants.v[i].name == e->variant) e->index = i;
        if (e->index < 0) {
            diag(c->m, SEV_ERROR, "UNKNOWN_NAME", e->start, e->end, "`%s` has no variant `%s`", d->name,
                 e->variant);
            check_all(c, e);
            return d->type;
        }
        check_fields(c, e, &d->variants.v[e->index].fields, arena_printf("`%s.%s`", d->name, e->variant));
    } else if (d->kind == D_RECORD) {
        e->kind = E_RECORD;
        check_fields(c, e, &d->params, arena_printf("`%s`", d->name));
    } else if (d->kind == D_REFINE) {
        e->kind = E_REFINE;
        if (bad_count(c, e, arena_printf("`%s`", d->name), 1)) return d->type;
        if (check_expr(c, e->args[0], d->te->type)->kind != TY_ERROR) note_static(c, e);
    } else {
        diag(c->m, SEV_ERROR, "UNKNOWN_NAME", e->start, e->end, "name a variant, as in `%s.%s`", d->name,
             d->variants.n ? d->variants.v[0].name : "Variant");
        check_all(c, e);
    }
    return d->type;
}

static Type *check_name(Checker *c, Expr *e) {
    Local *l = find_local(c, e->name);
    if (l) {
        l->read = true;
        e->kind = E_LOCAL;
        e->index = l->slot;
        if (c->pure && l->type->kind == TY_CAP) {
            diag(c->m, SEV_ERROR, "IMPURE_CONTRACT", e->start, e->end, "%s cannot use the capability `%s`",
                 c->pure, e->name);
            return T_ERR_;
        }
        return l->type;
    }
    Decl *d = find_decl(c->m, e->name, false);
    if (d && d->kind == D_CONST) {
        e->kind = E_CONST;
        e->decl = d;
        if (c->in_const && !d->mark)
            diag(c->m, SEV_ERROR, "BAD_CONST", e->start, e->end, "`%s` must be declared above this constant",
                 e->name);
        return d->te->type;
    }
    if (d) {
        diag(c->m, SEV_ERROR, "UNKNOWN_NAME", e->start, e->end,
             "`%s` is a function and must be called; functions are not values", e->name);
        return T_ERR_;
    }
    Diag *x = diag(c->m, SEV_ERROR, "UNKNOWN_NAME", e->start, e->end, "there is no name `%s` here", e->name);
    if (strcmp(e->name, "null") == 0 || strcmp(e->name, "nil") == 0) {
        diag_fix(x, FIX_SUGGESTION, e->start, e->end, "None", "use `None` with an Option type");
        return T_ERR_;
    }
    Near near = {e->name, NULL, 99};
    for (int i = 0; i < c->locals.n; i++) consider(&near, c->locals.v[i].name);
    for (int i = 0; i < c->m->decls.n; i++)
        if (c->m->decls.v[i]->kind == D_CONST) consider(&near, c->m->decls.v[i]->name);
    suggest(x, &near, e->start, e->end);
    return T_ERR_;
}

static Type *check_field(Checker *c, Expr *e) {
    Expr *o = e->args[0];
    /* `module.constant` parses as a field access. */
    if (o->kind == E_NAME && !find_local(c, o->name)) {
        Import *im = find_import(c->m, o->name);
        if (im) {
            if (!im->mod) return T_ERR_;
            Decl *d = find_decl(im->mod, e->name, false);
            if (!d || d->kind != D_CONST) {
                diag(c->m, SEV_ERROR, "UNKNOWN_NAME", e->start, e->end, "module `%s` has no constant `%s`",
                     o->name, e->name);
                return T_ERR_;
            }
            e->kind = E_CONST;
            e->mod = o->name;
            e->nargs = 0;
            e->decl = d;
            return d->te->type;
        }
    }
    Type *t = check_expr(c, o, NULL);
    if (t->kind == TY_ERROR) return t;
    if (t->kind == TY_NAMED && t->decl->kind == D_REFINE) {
        if (strcmp(e->name, "value") == 0) return e->index = -2, t->decl->te->type;
        diag(c->m, SEV_ERROR, "UNKNOWN_FIELD", e->start, e->end, "`%s` has only the field `value`",
             t->decl->name);
        return T_ERR_;
    }
    if (t->kind != TY_NAMED || t->decl->kind != D_RECORD) {
        diag(c->m, SEV_ERROR, "UNKNOWN_FIELD", e->start, e->end, "%s has no fields%s", type_name(t),
             t->kind == TY_OPTION   ? "; use `match`, or `option.or(x, fallback)` inside an expression"
             : t->kind == TY_RESULT ? "; use `match`, or `result.or(x, fallback)` inside an expression"
             : t->kind == TY_NAMED  ? "; use `match`"
                                    : "");
        return T_ERR_;
    }
    e->index = decl_find_field(&t->decl->params, e->name);
    if (e->index >= 0) return t->decl->params.v[e->index].te->type;
    Diag *d = diag(c->m, SEV_ERROR, "UNKNOWN_FIELD", e->name_start, e->name_end, "`%s` has no field `%s`",
                   t->decl->name, e->name);
    Near near = {e->name, NULL, 99};
    for (int i = 0; i < t->decl->params.n; i++) consider(&near, t->decl->params.v[i].name);
    suggest(d, &near, e->name_start, e->name_end);
    return T_ERR_;
}

static Type *check_binary(Checker *c, Expr *e) {
    Expr *a = e->args[0], *b = e->args[1];
    if (e->op == OP_AND || e->op == OP_OR) {
        check_expr(c, a, T_BOOL_);
        check_expr(c, b, T_BOOL_);
        return T_BOOL_;
    }
    if (e->op == OP_CONCAT) {
        check_expr(c, a, T_TEXT_);
        check_expr(c, b, T_TEXT_);
        return T_TEXT_;
    }
    if (e->op == OP_EQ || e->op == OP_NE) {
        if (needs_context(c, a)) {
            Type *t = check_expr(c, b, NULL);
            check_expr(c, a, t);
        } else {
            Type *t = check_expr(c, a, NULL);
            check_expr(c, b, t);
            if (t->kind == TY_CAP)
                err(c, "BAD_TYPE", e->start, e->end, "capabilities cannot be compared");
        }
        return T_BOOL_;
    }
    bool compare = e->op >= OP_LT && e->op <= OP_GE;
    Type *result = compare ? T_BOOL_ : T_INT_;
    if (!needs_context(c, a)) {
        Type *t = check_expr(c, a, NULL);
        if (t->kind == TY_TEXT || t->kind == TY_FLOAT) {
            Type *u = check_expr(c, b, needs_context(c, b) ? t : NULL);
            const char *use = t->kind == TY_TEXT
                                  ? (compare ? "text.compare(a, b)" : e->op == OP_ADD ? "`++`" : "a text function")
                                  : (compare ? "float.less(a, b)" : "float.add, float.sub, float.mul or float.div");
            Diag *d = diag(c->m, SEV_ERROR, "TYPE_MISMATCH", e->start, e->end,
                           "this operator is for Int only; for %s use %s", type_name(t), use);
            d->expected = "Int";
            d->actual = type_name(t);
            if (t->kind == TY_TEXT && u->kind == TY_TEXT && e->op == OP_ADD)
                diag_fix(d, FIX_MACHINE, e->name_start, e->name_end, "++", "use `++`");
            return t->kind == TY_TEXT && e->op == OP_ADD ? T_TEXT_ : compare ? T_BOOL_ : t;
        }
        if (t != T_INT_) mismatch(c, a, T_INT_, t);
    } else {
        check_expr(c, a, T_INT_);
    }
    check_expr(c, b, T_INT_);
    return result;
}

/* The call that a task runs. Its arguments are evaluated before it starts. */
static Type *check_task(Checker *c, Expr *e, Type *want) {
    if (e->kind != E_CALL) {
        err(c, "BAD_PARALLEL", e->start, e->end, "a task must be a single function call");
        return T_ERR_;
    }
    return check_expr(c, e, want);
}

static Type *infer(Checker *c, Expr *e, Type *want) {
    switch (e->kind) {
    case E_INT: return T_INT_;
    case E_FLOAT: return T_FLOAT_;
    case E_BOOL: return T_BOOL_;
    case E_TEXT: return T_TEXT_;
    case E_UNIT: return T_UNIT_;
    case E_LIST: {
        if (want && want->kind == TY_LIST) {
            for (int i = 0; i < e->nargs; i++) check_expr(c, e->args[i], want->a);
            return want;
        }
        int first = 0;
        while (first < e->nargs && needs_context(c, e->args[first])) first++;
        if (first == e->nargs) return want ? (check_all(c, e), T_ERR_) : unknown_type(c, e);
        Type *t = check_expr(c, e->args[first], NULL);
        for (int i = 0; i < e->nargs; i++)
            if (i != first) check_expr(c, e->args[i], t);
        if (t->kind == TY_CAP) {
            err(c, "CAPABILITY_ESCAPE", e->start, e->end, "capabilities cannot be stored in a list");
            return T_ERR_;
        }
        return t->kind == TY_ERROR ? t : wrap(TY_LIST, t, NULL);
    }
    case E_NAME: return check_name(c, e);
    case E_FIELD: return check_field(c, e);
    case E_CALL: return check_call(c, e, want);
    case E_CONSTRUCT: return check_construct(c, e, want);
    case E_REFINE_FROM: {
        Decl *d = resolve_type_decl(c, e->mod, e->name, e->start, e->name_start, e->name_end);
        if (!d || d->kind != D_REFINE) {
            check_all(c, e);
            if (d)
                diag(c->m, SEV_ERROR, "BAD_TYPE", e->start, e->end,
                     "`from` is only for types declared with `where`");
            return T_ERR_;
        }
        if (d->tparams.n) {
            d = solve_construct(c, e, d, want && want->kind == TY_OPTION ? want->a : NULL);
            if (!d) return T_ERR_;
        }
        e->decl = d;
        if (!bad_count(c, e, arena_printf("`%s.from`", d->name), 1)) check_expr(c, e->args[0], d->te->type);
        return wrap(TY_OPTION, d->type, NULL);
    }
    case E_BINARY: return check_binary(c, e);
    case E_UNARY: {
        Type *t = e->op == OP_NOT ? T_BOOL_ : T_INT_;
        check_expr(c, e->args[0], t);
        return t;
    }
    case E_TRY: {
        Type *ret = c->ret;
        if (!ret || ret->kind != TY_RESULT) {
            if (!ret || ret->kind != TY_ERROR)
                err(c, "BAD_TRY", e->start, e->end,
                    "`try` needs an enclosing function that returns a Result");
            check_all(c, e);
            return T_ERR_;
        }
        Type *t = check_expr(c, e->args[0], want && want->kind != TY_ERROR ? wrap(TY_RESULT, want, ret->b) : NULL);
        if (t->kind == TY_ERROR) return t;
        if (t->kind != TY_RESULT || t->b != ret->b) {
            diag(c->m, SEV_ERROR, "BAD_TRY", e->start, e->end,
                 "`try` needs a Result with error type %s, found %s", type_name(ret->b), type_name(t));
            return T_ERR_;
        }
        return t->a;
    }
    case E_PARALLEL: {
        Expr *call = e->args[0], *list = e->args[1];
        Type *xs = check_expr(c, list, NULL);
        if (xs->kind != TY_LIST && xs->kind != TY_ERROR)
            diag(c->m, SEV_ERROR, "BAD_TYPE", list->start, list->end, "`parallel` needs a List, not %s", type_name(xs));
        int mark = c->locals.n;
        e->index = add_local(c, e->name, xs->kind == TY_LIST ? xs->a : T_ERR_, e->name_start, e->name_end);
        Type *item = want && want->kind == TY_LIST ? want->a : NULL;
        bool within = e->nargs == 3;
        if (within) item = item && item->kind == TY_OPTION ? item->a : NULL;
        Type *t = check_task(c, call, item);
        pop_locals(c, mark);
        if (within) check_expr(c, e->args[2], NULL);
        if (t->kind == TY_ERROR || xs->kind == TY_ERROR) return T_ERR_;
        /* A task that misses the deadline gives None. */
        return wrap(TY_LIST, within ? wrap(TY_OPTION, t, NULL) : t, NULL);
    }
    case E_WITHIN:
        check_expr(c, e->args[0], type_make(TY_CAP, NULL, NULL, NULL, CAP_CLOCK, NULL));
        check_expr(c, e->args[1], T_INT_);
        return T_UNIT_;
    case E_HOLE: {
        if (!want) return unknown_type(c, e);
        if (want->kind == TY_ERROR) return want;
        Diag *d = diag(c->m, SEV_HOLE, "HOLE", e->start, e->end, "%s%sneeds a value of type %s",
                       e->text ? e->text : "hole", e->text ? ": " : " ", type_name(want));
        d->expected = type_name(want);
        for (int i = 0; i < c->locals.n; i++) {
            ScopeEntry s = {c->locals.v[i].name, c->locals.v[i].type};
            keep_push(d->scope, s);
            c->locals.v[i].read = true; /* likely to be used once filled */
        }
        return want;
    }
    default: return e->type ? e->type : T_ERR_;
    }
}

static Type *check_expr(Checker *c, Expr *e, Type *want) {
    /* An argument may be checked once to learn its type, and again against it. */
    Type *t = e->type ? e->type : infer(c, e, want);
    if (want && t != want) t = mismatch(c, e, want, t);
    return e->type = t;
}

/* ---- statements ---- */

static bool check_block(Checker *c, Block *b);

static int count_uses(Expr *e, int slot, Expr **last) {
    if (e->kind == E_LOCAL && e->index == slot) return *last = e, 1;
    int n = 0;
    for (int i = 0; i < e->nargs; i++) n += count_uses(e->args[i], slot, last);
    /* The call of a parallel expression is evaluated many times. */
    return e->kind == E_PARALLEL && n ? 2 : n;
}

/* The local that a statement replaces is handed over at its last use, so that it
 * can be changed in place. In `set m = map.set(m, k, map.get(m, k) ...)`, that is
 * the first argument, once the others are known: reading a local has no effect,
 * so nobody can tell the order. */
static void hand_over(Expr *e, int slot) {
    Expr *use = NULL;
    int uses = count_uses(e, slot, &use);
    if (uses == 1) use->move = true;
    if (uses < 2 || e->kind != E_CALL || !e->builtin || e->args[0]->kind != E_LOCAL || e->args[0]->index != slot) return;
    int id = e->builtin->id;
    if (id == B_MAP_SET || id == B_MAP_REMOVE || id == B_LIST_SET || id == B_LIST_PUSH) e->first_last = e->args[0]->move = true;
}

static const char *arm_text(Type *t, int tag) {
    if (t->kind == TY_OPTION) return tag ? "Some(value)" : "None";
    if (t->kind == TY_RESULT) return tag ? "Err(error)" : "Ok(value)";
    Variant *v = &t->decl->variants.v[tag];
    Buf b = {0};
    buf_printf(&b, "%s.%s", t->decl->name, v->name);
    for (int i = 0; i < v->fields.n; i++) buf_printf(&b, "%s%s", i ? ", " : "(", v->fields.v[i].name);
    if (v->fields.n) buf_putc(&b, ')');
    char *s = arena_strn(buf_str(&b), b.len);
    buf_free(&b);
    return s;
}

static bool check_arm(Checker *c, Arm *a, Type *t) {
    int nfields = 0;
    a->tag = -1;
    if (a->is || a->other) {
        if (a->other) diag(c->m, SEV_ERROR, "SYNTAX", a->start, a->end, "there is no `_` branch for %s; write one for every variant, so that none is forgotten", type_name(t));
        else diag(c->m, SEV_ERROR, "TYPE_MISMATCH", a->start, a->end, "expected a variant of %s", type_name(t));
        return check_block(c, &a->body);
    }
    if (t->kind == TY_NAMED) {
        Decl *d = t->decl;
        for (int i = 0; i < d->variants.n; i++)
            if (d->variants.v[i].name == a->variant) a->tag = i;
        bool named = a->type_name != NULL;
        Decl *q = named ? resolve_type_decl(c, a->mod, a->type_name, a->start, a->name_start, a->name_end) : NULL;
        if (a->tag < 0 || (named && q && q != decl_origin(d))) {
            diag(c->m, SEV_ERROR, "UNKNOWN_NAME", a->start, a->end, "this is not a variant of `%s`", d->name);
            a->tag = -1;
        } else if (!named) {
            Diag *x = diag(c->m, SEV_ERROR, "UNKNOWN_NAME", a->start, a->end, "write the variant as `%s.%s`",
                           d->name, a->variant);
            const char *mod = "";
            for (int i = 0; i < c->m->imports.n; i++)
                if (c->m->imports.v[i].mod == d->mod && d->mod != c->m) mod = arena_printf("%s.", c->m->imports.v[i].alias);
            diag_fix(x, FIX_MACHINE, a->start, a->start, arena_printf("%s%s.", mod, d->name), "qualify it");
        } else {
            a->decl = q;
        }
        if (a->tag >= 0) nfields = d->variants.v[a->tag].fields.n;
    } else {
        static const char *const names[2][2] = {{"None", "Some"}, {"Ok", "Err"}};
        for (int i = 0; i < 2 && !a->type_name; i++)
            if (strcmp(names[t->kind == TY_RESULT][i], a->variant) == 0) a->tag = i;
        if (a->tag < 0)
            diag(c->m, SEV_ERROR, "UNKNOWN_NAME", a->start, a->end, "arms of %s are %s and %s", type_name(t),
                 names[t->kind == TY_RESULT][0], names[t->kind == TY_RESULT][1]);
        nfields = t->kind == TY_OPTION ? a->tag : 1;
    }
    if (a->tag >= 0 && a->nbinds != nfields) {
        Diag *x = diag(c->m, SEV_ERROR, "ARGUMENT_COUNT", a->start, a->end,
                       "the pattern needs %d name%s, found %d", nfields, nfields == 1 ? "" : "s", a->nbinds);
        diag_fix(x, FIX_SUGGESTION, a->start, a->end, arm_text(t, a->tag),
                 arena_printf("write `%s`", arm_text(t, a->tag)));
    }
    int mark = c->locals.n;
    for (int i = 0; i < a->nbinds; i++) {
        Type *bt = T_ERR_;
        if (a->tag >= 0 && i < nfields)
            bt = t->kind == TY_NAMED ? t->decl->variants.v[a->tag].fields.v[i].te->type
                 : t->kind == TY_RESULT && a->tag == 1 ? t->b : t->a;
        int start = a->bind_at[i], end = start + (int)strlen(a->binds[i]);
        a->slots[i] = add_local(c, a->binds[i], bt, start, end);
        if (a->slots[i] >= 0) c->locals.v[c->locals.n - 1].bound = true;
    }
    bool falls = check_block(c, &a->body);
    pop_locals(c, mark);
    return falls;
}

/* A branch of a `match` or `if` that gives a value does so, or leaves. */
static void needs_value(Block *b) {
    Stmt *last = b->n ? b->v[b->n - 1] : NULL;
    if (last && last->as_value) return;
    b->must_leave = true;
}

/* `match` on a text or number: `_` stands for all the others, and is needed. */
static bool match_plain(Checker *c, Stmt *s, Type *t) {
    bool falls = false, other = false, bad = false;
    for (int i = 0; i < s->arms.n; i++) {
        Arm *a = s->arms.v[i];
        if (!a->is && !a->other) {
            diag(c->m, SEV_ERROR, "TYPE_MISMATCH", a->start, a->end, "expected %s or `_`, as %s is matched", t->kind == TY_TEXT ? "a text" : "a number", type_name(t));
            bad = true;
        } else if (other) {
            diag(c->m, SEV_ERROR, "DUPLICATE_ARM", a->start, a->end, "`_` stands for everything else, so nothing can come after it");
        }
        if (a->is) check_expr(c, a->is, t);
        for (int j = 0; a->is && j < i; j++) {
            Expr *b = s->arms.v[j]->is;
            if (b && b->kind == a->is->kind && (t->kind == TY_TEXT ? b->text_len == a->is->text_len && memcmp(b->text, a->is->text, (size_t)b->text_len) == 0 : b->ival == a->is->ival))
                diag(c->m, SEV_ERROR, "DUPLICATE_ARM", a->start, a->end, "this is already matched above");
        }
        other |= a->other;
        if (s->as_value) needs_value(&a->body);
        falls |= check_block(c, &a->body);
    }
    if (!other && !bad) {
        Diag *d = diag(c->m, SEV_ERROR, "NOT_EXHAUSTIVE", s->start, s->e->end, "`match` on %s needs a last branch `_` for everything else", type_name(t));
        diag_fix(d, FIX_SUGGESTION, s->end - 1, s->end - 1, s->as_value ? "_ => hole \"handle all others\",\n" : "_ => { hole \"handle all others\"; }\n", "add it as a hole");
    }
    return falls || !other;
}

static bool check_match(Checker *c, Stmt *s) {
    Type *t = check_expr(c, s->e, NULL);
    if (t->kind == TY_TEXT || t->kind == TY_INT) return match_plain(c, s, t);
    bool matchable = t->kind == TY_OPTION || t->kind == TY_RESULT ||
                     (t->kind == TY_NAMED && t->decl->kind == D_ENUM);
    if (!matchable) {
        if (t->kind != TY_ERROR)
            diag(c->m, SEV_ERROR, "BAD_TYPE", s->e->start, s->e->end,
                 "`match` works on Option, Result, enums, Text and Int, not %s; use `if`", type_name(t));
        return true;
    }
    if (s->as_value)
        for (int i = 0; i < s->arms.n; i++) needs_value(&s->arms.v[i]->body);
    int n = t->kind == TY_NAMED ? t->decl->variants.n : 2;
    bool *seen = arena((size_t)n + 1), falls = false, bad = false;
    for (int i = 0; i < s->arms.n; i++) {
        Arm *a = s->arms.v[i];
        falls |= check_arm(c, a, t);
        if (a->tag < 0) {
            bad = true;
        } else if (seen[a->tag]) {
            diag(c->m, SEV_ERROR, "DUPLICATE_ARM", a->start, a->end, "`%s` is already matched above",
                 a->variant);
        } else {
            seen[a->tag] = true;
        }
    }
    Buf missing = {0}, text = {0};
    for (int i = 0; i < n; i++)
        if (!seen[i]) {
            buf_printf(&missing, "%s%s", missing.len ? ", " : "", arm_text(t, i));
            buf_printf(&text, s->as_value ? "%s => hole \"handle this case\",\n" : "%s => { hole \"handle this case\"; }\n", arm_text(t, i));
        }
    if (missing.len && !bad) {
        int last = s->end - 2; /* a value before needs a comma after it */
        while (last > s->start && strchr(" \n\t\r", c->m->src[last])) last--;
        bool comma = s->as_value && s->arms.n && c->m->src[last] != ',' && c->m->src[last] != '}';
        Diag *d = diag(c->m, SEV_ERROR, "NOT_EXHAUSTIVE", s->start, s->e->end, "`match` is missing: %s",
                       buf_str(&missing));
        diag_fix(d, FIX_SUGGESTION, s->end - 1, s->end - 1, arena_printf("%s%s", comma ? ", " : "", buf_str(&text)),
                 "add the missing arms as holes");
    }
    buf_free(&missing);
    buf_free(&text);
    return falls;
}

static void check_invariants(Checker *c, Stmt *s) {
    const char *outer = c->pure;
    c->pure = "an invariant";
    for (int i = 0; i < s->invariants.n; i++) check_expr(c, s->invariants.v[i].e, T_BOOL_);
    for (int i = 0; i < s->measure.n; i++) check_expr(c, s->measure.v[i], T_INT_);
    c->pure = outer;
}

/* Tasks cannot name each other, because their names appear only after the block. */
static void check_parallel(Checker *c, Stmt *s) {
    if (s->e) check_expr(c, s->e, NULL);
    for (int i = 0; i < s->body.n; i++) {
        Stmt *t = s->body.v[i];
        if (t->kind != S_LET || !t->te) {
            err(c, "BAD_PARALLEL", t->start, t->end, "a `parallel` block holds only `let name: Type = function(...);`");
            continue;
        }
        Type *want = resolve_type(c, t->te, false);
        if (s->e && want->kind != TY_OPTION && want->kind != TY_ERROR) {
            Diag *d = diag(c->m, SEV_ERROR, "BAD_PARALLEL", t->te->start, t->te->end,
                           "with a deadline each result is an Option, which is None if the task was too late");
            const char *text = arena_printf("Option<%s>", type_name(want));
            diag_fix(d, FIX_SUGGESTION, t->te->start, t->te->end, text, arena_printf("write `%s`", text));
        } else if (s->e && want->kind == TY_OPTION) {
            want = want->a;
        }
        check_task(c, t->e, want);
    }
    for (int i = 0; i < s->body.n; i++) {
        Stmt *t = s->body.v[i];
        if (t->kind != S_LET || !t->te) continue;
        t->slot = add_local(c, t->name, t->te->type, t->name_start, t->name_end);
        if (t->slot >= 0) c->locals.v[c->locals.n - 1].stmt_start = t->start;
    }
}

/* Returns whether control can continue after the statement. */
static bool check_stmt(Checker *c, Stmt *s) {
    switch (s->kind) {
    case S_LET:
    case S_VAR: {
        Type *t;
        if (s->te) {
            t = resolve_type(c, s->te, s->kind == S_LET);
            if (s->body.n) {
                /* The branches set it, but cannot see it. */
                Type *outer = c->given;
                int outer_slot = c->given_slot, slot = strcmp(s->name, "_") == 0 ? -1 : c->nslots++;
                c->given = t;
                c->given_slot = slot;
                bool falls = check_block(c, &s->body);
                c->given = outer;
                c->given_slot = outer_slot;
                s->slot = add_local_at(c, s->name, t, s->name_start, s->name_end, slot);
                if (slot >= 0) {
                    c->locals.v[c->locals.n - 1].mutable = s->kind == S_VAR;
                    c->locals.v[c->locals.n - 1].stmt_start = s->start;
                }
                return falls;
            }
            check_expr(c, s->e, t);
        } else if (s->body.n) {
            t = T_ERR_;
            diag(c->m, SEV_ERROR, "MISSING_TYPE", s->name_start, s->name_end, "`%s` needs a type: `%s %s: Type = ...`", s->name,
                 s->kind == S_LET ? "let" : "var", s->name);
        } else {
            t = needs_context(c, s->e) ? T_ERR_ : check_expr(c, s->e, NULL);
            Diag *d = diag(c->m, SEV_ERROR, "MISSING_TYPE", s->name_start, s->name_end,
                           "`%s` needs a type: `%s %s: %s = ...`", s->name, s->kind == S_LET ? "let" : "var",
                           s->name, t->kind == TY_ERROR ? "Type" : type_name(t));
            if (t->kind != TY_ERROR)
                diag_fix(d, FIX_MACHINE, s->name_end, s->name_end, arena_printf(": %s", type_name(t)),
                         arena_printf("add `: %s`", type_name(t)));
        }
        s->slot = add_local(c, s->name, t, s->name_start, s->name_end);
        if (s->slot >= 0) {
            Local *l = &c->locals.v[c->locals.n - 1];
            l->mutable = s->kind == S_VAR;
            l->stmt_start = s->start;
        }
        return true;
    }
    case S_SET: {
        if (s->as_value && c->given) {
            check_expr(c, s->e, c->given);
            s->slot = c->given_slot;
            return true;
        }
        Local *l = find_local(c, s->name);
        Type *want = NULL;
        if (!l) {
            Diag *d = diag(c->m, SEV_ERROR, "UNKNOWN_NAME", s->name_start, s->name_end,
                           "there is no variable `%s` here", s->name);
            Near near = {s->name, NULL, 99};
            for (int i = 0; i < c->locals.n; i++)
                if (c->locals.v[i].mutable) consider(&near, c->locals.v[i].name);
            suggest(d, &near, s->name_start, s->name_end);
        } else {
            if (!l->mutable) {
                Diag *d = diag(c->m, SEV_ERROR, "NOT_MUTABLE", s->name_start, s->name_end,
                               "`%s` was not declared with `var`", s->name);
                if (!l->is_param && l->stmt_start && l->type->kind != TY_CAP)
                    diag_fix(d, FIX_SUGGESTION, l->stmt_start, l->stmt_start + 3, "var", "declare it with `var`");
            }
            l->set = true;
            want = l->type;
            s->slot = l->slot;
        }
        if (want || !needs_context(c, s->e)) check_expr(c, s->e, want);
        if (l) hand_over(s->e, s->slot);
        return true;
    }
    case S_IF: {
        check_expr(c, s->e, T_BOOL_);
        if (s->as_value) {
            needs_value(&s->body);
            needs_value(&s->els);
        }
        bool a = check_block(c, &s->body);
        bool b = s->has_else ? check_block(c, &s->els) : true;
        return a || b;
    }
    case S_WHILE: {
        check_expr(c, s->e, T_BOOL_);
        bool outer = c->saw_break;
        check_invariants(c, s);
        c->saw_break = false;
        c->loops++;
        check_block(c, &s->body);
        c->loops--;
        bool endless = s->e->kind == E_BOOL && s->e->ival && !c->saw_break;
        c->saw_break = outer;
        return !endless;
    }
    case S_FOR: {
        Type *t = check_expr(c, s->e, NULL);
        if (t->kind != TY_LIST && t->kind != TY_ERROR)
            diag(c->m, SEV_ERROR, "BAD_TYPE", s->e->start, s->e->end, "`for` iterates over a List, not %s%s",
                 type_name(t),
                 t->kind == TY_MAP ? "; use map.keys(m)" : t->kind == TY_TEXT ? "; use text.chars(t)"
                 : t->kind == TY_INT ? "; use int.range(0, n)" : "");
        int mark = c->locals.n;
        check_invariants(c, s);
        s->slot = add_local(c, s->name, t->kind == TY_LIST ? t->a : T_ERR_, s->name_start, s->name_end);
        if (s->slot >= 0) c->locals.v[c->locals.n - 1].bound = true;
        bool outer = c->saw_break;
        c->loops++;
        check_block(c, &s->body);
        c->loops--;
        c->saw_break = outer;
        pop_locals(c, mark);
        return true;
    }
    case S_PARALLEL: check_parallel(c, s); return true;
    case S_MATCH: return check_match(c, s);
    case S_RETURN:
        if (!c->ret) {
            err(c, "UNREACHABLE", s->start, s->end, "tests do not return a value");
            if (!needs_context(c, s->e)) check_expr(c, s->e, NULL);
        } else {
            check_expr(c, s->e, c->ret);
        }
        return false;
    case S_EXPECT: check_expr(c, s->e, T_BOOL_); return true;
    case S_EXPR: {
        Expr *x = s->e->kind == E_TRY ? s->e->args[0] : s->e;
        if (x->kind != E_CALL && x->kind != E_HOLE) {
            err(c, "UNUSED_RESULT", s->start, s->end, "only a call or a hole can be a statement");
            if (!needs_context(c, s->e)) check_expr(c, s->e, NULL);
            return true;
        }
        Type *t = x->kind == E_HOLE || s->e->kind == E_TRY ? check_expr(c, s->e, T_UNIT_)
                                                           : check_expr(c, s->e, NULL);
        if (t->kind != TY_UNIT && t->kind != TY_ERROR) {
            Diag *d = diag(c->m, SEV_ERROR, "UNUSED_RESULT", s->start, s->end, "this %s result is ignored",
                           type_name(t));
            if (t->kind == TY_RESULT)
                diag_fix(d, FIX_SUGGESTION, s->start, s->start, "try ", "pass a failure to the caller with `try`");
            diag_fix(d, FIX_SUGGESTION, s->start, s->start, arena_printf("let _: %s = ", type_name(t)),
                     "discard it explicitly");
        }
        return true;
    }
    case S_BREAK:
    case S_CONTINUE:
        if (!c->loops)
            err(c, "BAD_BREAK", s->start, s->end, "this statement is only valid inside a loop");
        if (s->kind == S_BREAK) c->saw_break = true;
        return false;
    }
    return true;
}

static bool check_block(Checker *c, Block *b) {
    int mark = c->locals.n;
    bool falls = true, warned = false;
    for (int i = 0; i < b->n; i++) {
        if (!falls && !warned) {
            diag(c->m, SEV_WARNING, "UNREACHABLE", b->v[i]->start, b->v[i]->end,
                 "control never reaches this statement");
            warned = true;
        }
        falls = check_stmt(c, b->v[i]) && falls;
    }
    if (b->must_leave && falls)
        diag(c->m, SEV_ERROR, "MISSING_RETURN", b->start, b->end, "this branch gives no value, so it has to leave with `return`, `break` or `continue`");
    pop_locals(c, mark);
    return falls;
}

/* ---- declarations ---- */

static void check_main(Checker *c, Decl *d) {
    bool ok = !d->tparams.n;
    ok &= d->te->type->kind == TY_INT || d->te->type->kind == TY_ERROR;
    bool seen[CAP_COUNT] = {0};
    for (int i = 0; i < d->params.n; i++) {
        Type *t = d->params.v[i].te->type;
        if (t->kind == TY_ERROR || (i == 0 && t == wrap(TY_LIST, T_TEXT_, NULL))) continue;
        if (t->kind != TY_CAP || seen[t->cap]) ok = false;
        else seen[t->cap] = true;
    }
    if (!ok)
        err(c, "BAD_MAIN", d->name_start, d->name_end,
            "`main` takes an optional `args: List<Text>`, then distinct capabilities, and returns Int");
}

static void check_body(Checker *c, Decl *d) {
    c->d = c->env = d;
    c->locals.n = c->nslots = c->loops = 0;
    c->ret = NULL;
    c->pure = NULL;
    c->in_const = false;
    if (d->kind == D_REFINE) {
        c->pure = "a refinement";
        add_local(c, interns("value"), d->te->type, d->name_start, d->name_end);
        check_expr(c, d->e, T_BOOL_);
        if (!c->locals.v[0].read)
            diag(c->m, SEV_WARNING, "UNUSED_NAME", d->e->start, d->e->end, "the condition does not use `value`");
        c->locals.n = 0;
    } else if (d->kind == D_CONST) {
        c->pure = "a constant";
        c->in_const = true;
        check_expr(c, d->e, d->te->type);
        d->mark = 1;
    } else if (d->kind == D_FN || d->kind == D_TEST) {
        for (int i = 0; i < d->params.n; i++) {
            Param *p = &d->params.v[i];
            int slot = add_local(c, p->name, p->te->type, p->start, p->end);
            if (slot < 0) c->nslots++; /* `_` still occupies its argument position */
            else c->locals.v[c->locals.n - 1].is_param = true;
        }
        c->pure = "a contract";
        for (int i = 0; i < d->contracts.n; i++) {
            Contract *k = &d->contracts.v[i];
            int mark = c->locals.n, slots = c->nslots;
            if (k->ensures) {
                if (d->kind == D_TEST) {
                    err(c, "SYNTAX", k->start, k->end, "tests have `requires` but not `ensures`");
                    continue;
                }
                add_local(c, interns("result"), d->te->type, k->start, k->end);
                /* A contract that ignores the result is legal, if odd. */
                c->locals.v[c->locals.n - 1].read = true;
            }
            check_expr(c, k->e, T_BOOL_);
            pop_locals(c, mark);
            /* Every `ensures` shares the slot after the parameters. */
            c->nslots = k->ensures ? slots : c->nslots;
        }
        for (int i = 0; i < d->measure.n; i++) check_expr(c, d->measure.v[i], T_INT_);
        if (d->foreign) {
            /* What crosses the border is JSON, so only what has that form can cross. */
            Type *t = d->te->type;
            bool host = false, other = false;
            for (int i = 0; i < d->params.n; i++) {
                Type *a = d->params.v[i].te->type;
                if (a->kind == TY_CAP) host |= a->cap == CAP_HOST, other |= a->cap != CAP_HOST;
                else if (a->kind != TY_ERROR && json_unsupported(a))
                    diag(c->m, SEV_ERROR, "BAD_FOREIGN", d->params.v[i].start, d->params.v[i].end, "%s cannot be passed to a host: %s",
                         type_name(a), json_unsupported(a));
            }
            if (!host || other)
                err(c, "BAD_FOREIGN", d->name_start, d->name_end, "a foreign function takes a `Host`, and no other capability");
            if (t->kind != TY_ERROR && (t->kind != TY_RESULT || t->b != T_TEXT_ || json_unsupported(t->a)))
                err(c, "BAD_FOREIGN", d->te->start, d->te->end, "a foreign function returns Result<T, Text>, where T has a JSON form");
            if (d->tparams.n || d->measure.n || (c->m == c->p->root && strcmp(d->name, "main") == 0))
                err(c, "BAD_FOREIGN", d->name_start, d->name_end, "a foreign function has no type parameters and no measure, and is not `main`");
            c->nslots = d->params.n + 1;
            c->locals.n = 0;
            d->nslots = c->nslots;
            return;
        }
        c->nslots = d->params.n + 1;
        c->pure = d->kind == D_TEST ? "a test" : NULL;
        c->ret = d->kind == D_FN ? d->te->type : NULL;
        bool falls = check_block(c, &d->body);
        if (d->kind == D_FN && falls && c->ret->kind != TY_UNIT && c->ret->kind != TY_ERROR)
            diag(c->m, SEV_ERROR, "MISSING_RETURN", d->name_start, d->name_end,
                 "`%s` can reach its end without returning %s", d->name, type_name(c->ret));
        pop_locals(c, 0);
        if (d->kind == D_FN && c->m == c->p->root && strcmp(d->name, "main") == 0) check_main(c, d);
    }
    d->nslots = c->nslots;
}

static void check_signature(Checker *c, Decl *d) {
    c->env = d;
    TypeKind k;
    int nargs, cap;
    if (d->kind <= D_REFINE) {
        if (builtin_type(d->name, &k, &nargs, &cap) || strcmp(d->name, "Some") == 0 ||
            strcmp(d->name, "None") == 0 || strcmp(d->name, "Ok") == 0 || strcmp(d->name, "Err") == 0 ||
            (c->m != c->p->prelude && find_decl(c->p->prelude, d->name, true)))
            diag(c->m, SEV_ERROR, "DUPLICATE_NAME", d->name_start, d->name_end, "`%s` is built in", d->name);
    }
    for (int i = 0; i < d->params.n; i++) {
        Param *p = &d->params.v[i];
        resolve_type(c, p->te, d->kind == D_FN);
        for (int j = 0; d->kind == D_RECORD && j < i; j++)
            if (d->params.v[j].name == p->name)
                diag(c->m, SEV_ERROR, "DUPLICATE_NAME", p->start, p->end, "field `%s` is declared twice", p->name);
    }
    for (int i = 0; i < d->variants.n; i++) {
        Variant *v = &d->variants.v[i];
        for (int j = 0; j < i; j++)
            if (d->variants.v[j].name == v->name)
                diag(c->m, SEV_ERROR, "DUPLICATE_NAME", v->start, v->end, "variant `%s` is declared twice", v->name);
        for (int j = 0; j < v->fields.n; j++) {
            resolve_type(c, v->fields.v[j].te, false);
            for (int l = 0; l < j; l++)
                if (v->fields.v[l].name == v->fields.v[j].name)
                    diag(c->m, SEV_ERROR, "DUPLICATE_NAME", v->fields.v[j].start, v->fields.v[j].end,
                         "field `%s` is declared twice", v->fields.v[j].name);
        }
    }
    if (d->te) resolve_type(c, d->te, false);
}

/* Give a generic its opaque parameters, before anything refers to it. */
static void open_generic(Checker *c, Decl *d) {
    TypeKind k;
    int nargs, cap, n = d->tparams.n;
    d->pristine = clone_decl(d);
    d->targs = arena((size_t)n * sizeof *d->targs);
    for (int i = 0; i < n; i++) {
        const char *name = d->tparams.v[i];
        d->targs[i] = type_make(TY_VAR, NULL, NULL, d, 0, name);
        bool taken = builtin_type(name, &k, &nargs, &cap) || find_decl(c->m, name, true);
        for (int j = 0; j < i; j++) taken |= d->tparams.v[j] == name;
        if (taken)
            diag(c->m, SEV_ERROR, "DUPLICATE_NAME", d->name_start, d->name_end,
                 "the type parameter `%s` has the name of another type", name);
    }
}

/* Least nesting depth of any value, or 0 while unknown. */
static int type_depth(Type *t) {
    if (t->kind == TY_NAMED) return t->decl->min_depth ? t->decl->min_depth + 1 : 0;
    if (t->kind == TY_RESULT) {
        int a = type_depth(t->a), b = type_depth(t->b);
        return !a ? b : !b || a < b ? a : b;
    }
    return 1;
}

int fields_depth(Params *ps) {
    int max = 1;
    for (int i = 0; i < ps->n; i++) {
        int d = type_depth(ps->v[i].te->type);
        if (!d) return 0;
        if (d > max) max = d;
    }
    return max;
}

static bool update_depth(Decl *d) {
    if (d->kind > D_REFINE || (d->tparams.n && !d->generic)) return false;
    int best = d->kind == D_RECORD ? fields_depth(&d->params) : 0;
    if (d->kind == D_REFINE) best = type_depth(d->te->type);
    for (int k = 0; k < d->variants.n; k++) {
        int v = fields_depth(&d->variants.v[k].fields);
        if (v && (!best || v < best)) best = v;
    }
    if (!best || (d->min_depth && best >= d->min_depth)) return false;
    d->min_depth = best;
    return true;
}

static void check_constructible(Program *p) {
    for (bool changed = true; changed;) {
        changed = false;
        for (int i = 0; i < p->mods.n; i++)
            for (int j = 0; j < p->mods.v[i]->decls.n; j++) changed |= update_depth(p->mods.v[i]->decls.v[j]);
        for (int i = 0; i < p->instances.n; i++) changed |= update_depth(p->instances.v[i]);
    }
    for (int i = 0; i < p->mods.n; i++)
        for (int j = 0; j < p->mods.v[i]->decls.n; j++) {
            Decl *d = p->mods.v[i]->decls.v[j];
            /* A generic type is judged by the instance over its own parameters. */
            Decl *judge = d->tparams.n && d->kind <= D_REFINE && d->type->kind == TY_NAMED ? d->type->decl : d;
            if (d->kind <= D_REFINE && !judge->min_depth)
                diag(p->mods.v[i], SEV_ERROR, "INFINITE_TYPE", d->name_start, d->name_end,
                     "no value of `%s` can ever be built", d->name);
        }
}

/* A refinement whose base leads back to itself has no representation. */
static bool refine_cycle(Decl *d) {
    Decl *x = d;
    for (int i = 0; i < 1000; i++) {
        if (x->kind != D_REFINE || x->te->type->kind != TY_NAMED) return false;
        x = x->te->type->decl;
        if (x == d) return true;
    }
    return true;
}

/* Bodies of instances. They can only repeat what the generic already reported,
 * so their diagnostics are dropped, but a surprise must not pass silently. */
static void check_instances(Checker *c) {
    Program *p = c->p;
    for (; p->pending < p->instances.n; p->pending++) {
        Decl *d = p->instances.v[p->pending];
        if (d->opaque) continue;
        c->m = d->mod;
        int errors = p->errors, before = p->muted_errors;
        p->mute++;
        check_body(c, d);
        p->mute--;
        if (p->muted_errors > before && errors == 0)
            diag(d->mod, SEV_ERROR, "BAD_INSTANCE", d->name_start, d->name_end, "`%s` cannot be used with <%s>",
                 d->name, type_name(d->targs[0]));
    }
}

static void check_canonical(Module *m) {
    Buf b = {0};
    fmt_module(&b, m);
    if (b.len != (size_t)m->len || memcmp(buf_str(&b), m->src, b.len) != 0) {
        int i = 0;
        while (i < m->len && (size_t)i < b.len && m->src[i] == b.p[i]) i++;
        diag(m, SEV_WARNING, "NOT_CANONICAL", i, i, "formatting differs from the canonical form starting here");
    }
    buf_free(&b);
}

void check_program(Program *p) {
    for (int i = 0; i < p->mods.n; i++)
        if (p->mods.v[i]->broken) return;
    Checker c = {.p = p};
    for (int i = 0; i < p->mods.n; i++) build_index(p->mods.v[i]);
    for (int i = 0; i < p->mods.n; i++) {
        c.m = p->mods.v[i];
        for (int j = 0; j < c.m->decls.n; j++) {
            Decl *d = c.m->decls.v[j];
            if (d->tparams.n) open_generic(&c, d);
            else if (d->kind <= D_REFINE) d->type = type_make(TY_NAMED, NULL, NULL, d, 0, NULL);
        }
    }
    for (int i = 0; i < p->mods.n; i++) {
        c.m = p->mods.v[i];
        for (int j = 0; j < c.m->decls.n; j++) {
            Decl *d = c.m->decls.v[j];
            check_signature(&c, d);
            if (d->tparams.n && d->kind <= D_REFINE)
                d->type = instance_type(&c, d, d->targs, d->name_start, d->name_end);
        }
    }
    bool cyclic = false;
    for (int i = 0; i < p->mods.n; i++)
        for (int j = 0; j < p->mods.v[i]->decls.n; j++) {
            Decl *d = p->mods.v[i]->decls.v[j];
            if (d->kind != D_REFINE) continue;
            Decl *judge = d->tparams.n && d->type->kind == TY_NAMED ? d->type->decl : d;
            if (!refine_cycle(judge)) continue;
            diag(p->mods.v[i], SEV_ERROR, "INFINITE_TYPE", d->name_start, d->name_end,
                 "`%s` is defined in terms of itself", d->name);
            cyclic = true;
        }
    if (cyclic) {
        free(c.locals.v);
        return; /* values of such a type have no representation to reason about */
    }
    /* Constants first, dependencies before dependents, so that `mark` means "already checked". */
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < p->order.n; i++) {
            c.m = p->order.v[i];
            for (int j = 0; j < c.m->decls.n; j++)
                if ((c.m->decls.v[j]->kind == D_CONST) == (pass == 0)) check_body(&c, c.m->decls.v[j]);
        }
    /* Tests exercise a generic contract with every parameter as Int. */
    for (int i = 0; i < p->root->decls.n; i++) {
        Decl *d = p->root->decls.v[i];
        if (d->kind != D_FN || !d->tparams.n) continue;
        Type *ints[4] = {T_INT_, T_INT_, T_INT_, T_INT_};
        c.m = p->root;
        d->sample = instantiate(&c, d, ints, d->name_start, d->name_end);
    }
    check_instances(&c);
    check_constructible(p);
    for (int i = 0; i < p->mods.n; i++) {
        Module *m = p->mods.v[i];
        for (int j = 0; j < m->imports.n; j++)
            if (!m->imports.v[j].used)
                diag(m, SEV_WARNING, "UNUSED_IMPORT", m->imports.v[j].start, m->imports.v[j].end,
                     "`%s` is never used", m->imports.v[j].alias);
        /* The layout of a package is up to those who share it. */
        bool package = m != p->root && (strncmp(m->path, "packages/", 9) == 0 || strstr(m->path, "/packages/"));
        if (m != p->prelude && m->parsed_ok && !package) check_canonical(m);
    }
    free(c.locals.v);
    if (p->errors) return;
    /* A measure is compared between calls within a group. */
    bool measured = false;
    for (int i = 0; i < p->mods.n; i++)
        for (int j = 0; j < p->mods.v[i]->decls.n; j++) measured |= p->mods.v[i]->decls.v[j]->measure.n > 0;
    if (measured) find_groups(p);
    check_security(p);
    check_static_contracts(p);
}
