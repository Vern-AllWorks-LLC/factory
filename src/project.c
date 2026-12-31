/* Factory: work on all files of a project at once.
 *
 * The project is what lies below the folder that a command is started in. A
 * change to one file can break others that import it, and they are not named
 * in it, so they have to be looked for.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include "project.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "os.h"
#include "query.h"

#define MAX_FILES 20000

/* ---- files ---- */

static bool ends_with(const char *s, const char *end) {
    size_t n = strlen(s), k = strlen(end);
    return n >= k && strcmp(s + n - k, end) == 0;
}

static int by_name(const void *a, const void *b) { return strcmp(*(const char *const *)a, *(const char *const *)b); }

static void collect(Folder *f, const char *path, const char *prefix, int depth, Files *out) {
    static const char *const skip[] = {"node_modules", "target", "build", "dist", "packages", "vendor", "__pycache__"};
    Names names = {0};
    if (depth > 16 || out->n > MAX_FILES || os_list_beneath(f, path, &names)) return;
    if (names.n) qsort(names.v, (size_t)names.n, sizeof *names.v, by_name);
    for (int i = 0; i < names.n; i++) {
        const char *name = names.v[i], *full = strcmp(path, ".") == 0 ? name : arena_printf("%s/%s", path, name);
        bool skipped = name[0] == '.';
        for (size_t k = 0; k < sizeof skip / sizeof *skip; k++) skipped |= strcmp(name, skip[k]) == 0;
        if (ends_with(name, ".fact")) keep_push(*out, arena_printf("%s%s", prefix, full));
        else if (!skipped && !strchr(name, '.')) collect(f, full, prefix, depth + 1, out); /* fails if it is no folder */
    }
    free(names.v);
}

bool is_folder(const char *path) {
    const char *err = NULL;
    Folder *f = os_open_folder(path, &err);
    if (!f) return false;
    os_close_folder(f);
    return true;
}

const char *project_files(const char *folder, Files *out) {
    const char *err = NULL;
    while (strncmp(folder, "./", 2) == 0 && folder[2]) folder += 2;
    Folder *f = os_open_folder(folder, &err);
    if (!f) return err ? err : "cannot open the folder";
    bool here = strcmp(folder, ".") == 0 || strcmp(folder, "./") == 0;
    collect(f, ".", here ? "" : arena_printf("%s%s", folder, ends_with(folder, "/") ? "" : "/"), 0, out);
    os_close_folder(f);
    return out->n > MAX_FILES ? "there are too many files" : NULL;
}

static const char *plain_path(const char *path) {
    while (strncmp(path, "./", 2) == 0) path += 2;
    return path;
}

static Module *find_module(Program *p, const char *path) {
    for (int i = 0; i < p->mods.n; i++)
        if (p->mods.v[i] != p->prelude && strcmp(p->mods.v[i]->path, path) == 0) return p->mods.v[i];
    return NULL;
}

/* Load and check a file on a heap of its own, call fn, and forget all of it. */
static bool with_program(const char *path, void (*fn)(void *ctx, Program *p), void *ctx) {
    Heap *heap = heap_new(NULL), *before = heap_use(heap);
    Program *p = load_program(path, NULL);
    if (p) {
        check_program(p);
        fn(ctx, p);
    }
    heap_use(before);
    heap_free(heap);
    return p != NULL;
}

/* ---- changes ---- */

typedef struct {
    Changes *changes;
    bool touched;
    int errors;
    Buf *diags;    /* if set, gets the diagnostics as JSON */
    Buf canonical; /* of the file itself */
    bool parsed;
} Look;

static void look(void *ctx, Program *p) {
    Look *l = ctx;
    for (int i = 0; i < l->changes->n; i++) l->touched |= find_module(p, l->changes->v[i].path) != NULL;
    l->errors = p->errors;
    l->parsed = p->root->parsed_ok;
    if (l->parsed) fmt_module(&l->canonical, p->root);
    if (!l->diags) return;
    /* The files are written in canonical form, so that warning would mislead. */
    int kept = 0;
    for (int i = 0; i < p->diags.n; i++)
        if (strcmp(p->diags.v[i]->code, "NOT_CANONICAL") != 0) p->diags.v[kept++] = p->diags.v[i];
    p->diags.n = kept;
    diags_json(p, l->diags);
}

/* While this is in use, files are read as changed. */
static void overlay(Changes *c) {
    static _Thread_local SourceFile files[1024];
    int n = c ? (c->n < 1024 ? c->n : 1024) : 0;
    for (int i = 0; i < n; i++) files[i] = (SourceFile){.path = c->v[i].path, .text = c->v[i].text, .len = (int)strlen(c->v[i].text)};
    memory_files = files;
    memory_file_count = n;
}

/* Write all files, or put back those that were written. */
static const char *write_all(Changes *c, Buf *texts) {
    Buf *old = arena(((size_t)c->n + 1) * sizeof *old);
    bool *was = arena(((size_t)c->n + 1) * sizeof *was);
    for (int i = 0; i < c->n; i++) was[i] = read_file(c->v[i].path, &old[i]);
    const char *error = NULL;
    int done = 0;
    for (; done < c->n && !error; done++)
        if (!write_file_atomic(c->v[done].path, buf_str(&texts[done]), texts[done].len)) error = arena_printf("cannot write `%s`: %s", c->v[done].path, strerror(errno));
    for (int i = 0; error && i < done - 1; i++) {
        if (was[i]) write_file_atomic(c->v[i].path, buf_str(&old[i]), old[i].len);
        else os_remove_file(c->v[i].path);
    }
    for (int i = 0; i < c->n; i++) buf_free(&old[i]);
    return error;
}

bool project_change(Changes *c, bool write, Buf *out) {
    Files files = {0};
    if (project_files(".", &files)) files.n = 0; /* then only the changed files are known */
    int listed = files.n;
    for (int i = 0; i < c->n; i++) {
        bool known = false;
        for (int j = 0; j < listed; j++) known |= strcmp(files.v[j], c->v[i].path) == 0;
        if (!known) keep_push(files, c->v[i].path);
    }
    Buf list = {0}, *texts = arena(((size_t)c->n + 1) * sizeof *texts);
    bool ok = true;
    for (int i = 0; i < files.n; i++) {
        int own = -1;
        for (int j = 0; j < c->n; j++)
            if (strcmp(c->v[j].path, files.v[i]) == 0) own = j;
        /* Most files have nothing to do with the change, as it was or as it will be. */
        Look before = {.changes = c}, after = {.changes = c};
        with_program(files.v[i], look, &before);
        Buf diags = {0};
        after.diags = &diags;
        overlay(c);
        with_program(files.v[i], look, &after);
        overlay(NULL);
        bool fine = after.errors == 0 || after.errors < before.errors || (own < 0 && after.errors <= before.errors);
        fine &= own < 0 || after.parsed;
        if (own >= 0) texts[own] = after.canonical;
        else buf_free(&after.canonical);
        buf_free(&before.canonical);
        if (own >= 0 || ((before.touched || after.touched) && !fine)) {
            buf_puts(&list, list.len ? ",{\"file\":" : "{\"file\":");
            json_cstr(&list, files.v[i]);
            buf_printf(&list, ",\"ok\":%s,\"changed\":%s,\"errors\":%d,\"diagnostics\":%s", fine ? "true" : "false", own >= 0 ? "true" : "false", after.errors, buf_str(&diags));
            if (own >= 0 && !write && after.parsed) {
                buf_puts(&list, ",\"source\":");
                json_str(&list, buf_str(&texts[own]), texts[own].len);
            }
            buf_putc(&list, '}');
            ok &= fine;
        }
        buf_free(&diags);
    }
    const char *error = ok && write ? write_all(c, texts) : NULL;
    if (error) ok = false;
    buf_printf(out, "\"ok\":%s,\"written\":%s", ok ? "true" : "false", ok && write ? "true" : "false");
    if (error) {
        buf_puts(out, ",\"error\":");
        json_cstr(out, error);
    }
    buf_printf(out, ",\"files\":[%s]", buf_str(&list));
    buf_free(&list);
    for (int i = 0; i < c->n; i++) buf_free(&texts[i]);
    return ok;
}

/* ---- uses in other files ---- */

typedef struct {
    const char *path, *name;
    void (*fn)(void *ctx, Program *user, Decl *target);
    void *ctx;
} Search;

static void search(void *ctx, Program *p) {
    Search *s = ctx;
    Module *m = find_module(p, s->path);
    Decl *d = m && m != p->root ? find_symbol(m, s->name) : NULL;
    if (d) s->fn(s->ctx, p, d);
}

void project_uses(Program *p, Decl *d, void (*fn)(void *, Program *, Decl *), void *ctx) {
    Files files = {0};
    if (project_files(".", &files)) return;
    Search s = {d->mod->path, decl_id(d), fn, ctx};
    for (int i = 0; i < files.n; i++)
        if (!find_module(p, files.v[i])) with_program(files.v[i], search, &s);
}

/* ---- rename ---- */

typedef struct {
    int start, end;
} Range;

typedef struct {
    Decl *want;
    VEC(Range) v;
} Ranges;

static void gather(void *ctx, Decl *t, int start, int end) {
    Ranges *r = ctx;
    Range x = {start, end};
    if (t == r->want) vec_push(r->v, x);
}

static int by_start(const void *a, const void *b) { return ((const Range *)a)->start - ((const Range *)b)->start; }

typedef struct {
    const char *path, *from, *to;
    Buf text;
    int uses;
} Rename;

static void rename_in(void *ctx, Program *p) {
    Rename *n = ctx;
    Module *m = find_module(p, n->path);
    Decl *d = m ? find_symbol(m, n->from) : NULL;
    if (!d) return;
    Ranges r = {.want = d};
    Range own = {d->name_start, d->name_end};
    if (m == p->root) vec_push(r.v, own);
    for (int i = 0; i < p->root->decls.n; i++) visit_refs(p->root->decls.v[i], gather, &r);
    if (r.v.n) qsort(r.v.v, (size_t)r.v.n, sizeof *r.v.v, by_start);
    int pos = 0;
    for (int i = 0; i < r.v.n; i++) {
        if (r.v.v[i].start < pos) continue;
        buf_putn(&n->text, p->root->src + pos, (size_t)(r.v.v[i].start - pos));
        buf_puts(&n->text, n->to);
        pos = r.v.v[i].end;
        n->uses++;
    }
    buf_puts(&n->text, p->root->src + pos);
    free(r.v.v);
}

static int refuse(Buf *out, const char *msg) {
    buf_puts(out, "{\"ok\":false,\"error\":");
    json_cstr(out, msg);
    buf_puts(out, "}\n");
    return 1;
}

int cmd_rename(const char *path, const char *from, const char *to, bool write, Buf *out) {
    path = plain_path(path);
    Program *p = load_program(path, NULL);
    if (!p) return refuse(out, arena_printf("cannot read `%s`: %s", path, strerror(errno)));
    check_program(p);
    if (p->errors) return refuse(out, "the file has errors; run `factory check` and repair them first");
    Decl *d = find_symbol(p->root, from);
    if (!d || d->kind == D_TEST) return refuse(out, arena_printf("there is no declaration `%s`", from));
    for (const char *c = to; *c || c == to; c++)
        if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || *c == '_' || (c > to && *c >= '0' && *c <= '9')))
            return refuse(out, arena_printf("`%s` is not a name", to));
    Files files = {0};
    if (project_files(".", &files)) files.n = 0;
    bool listed = false;
    for (int i = 0; i < files.n; i++) listed |= strcmp(files.v[i], path) == 0;
    if (!listed) keep_push(files, path);
    Changes changes = {0};
    for (int i = 0; i < files.n; i++) {
        Rename n = {.path = path, .from = from, .to = to};
        with_program(files.v[i], rename_in, &n);
        if (n.uses) {
            Change c = {files.v[i], arena_strn(buf_str(&n.text), n.text.len)};
            keep_push(changes, c);
        }
        buf_free(&n.text);
    }
    buf_putc(out, '{');
    bool ok = project_change(&changes, write, out);
    /* As before there were several files. */
    if (ok && !write && changes.n == 1) {
        buf_puts(out, ",\"source\":");
        Look l = {.changes = &changes};
        overlay(&changes);
        with_program(path, look, &l);
        overlay(NULL);
        json_str(out, buf_str(&l.canonical), l.canonical.len);
        buf_free(&l.canonical);
    }
    buf_puts(out, "}\n");
    return ok ? 0 : 1;
}

/* ---- several edits ---- */

typedef struct {
    const char *s;
    size_t n;
} Raw;

typedef struct {
    Changes changes;
    const char *error;
    int index;
} Batch;

static const char *text_of(Raw o, const char *key) {
    Raw v;
    Buf b = {0};
    bool ok = json_member(o.s, o.n, key, &v.s, &v.n) && json_text(v.s, v.n, &b) && strlen(buf_str(&b)) == b.len;
    const char *s = ok ? arena_strn(buf_str(&b), b.len) : NULL;
    buf_free(&b);
    return s;
}

static bool batch_step(void *ctx, const char *k, size_t kn, const char *v, size_t vn) {
    Batch *b = ctx;
    Raw e = {v, vn};
    (void)k, (void)kn;
    b->index++;
    const char *path = text_of(e, "file"), *source = text_of(e, "source"), *node = text_of(e, "node"), *with = text_of(e, "with"),
               *before = text_of(e, "before"), *after = text_of(e, "after");
    Raw del;
    bool delete = json_member(e.s, e.n, "delete", &del.s, &del.n) && del.n == 4 && memcmp(del.s, "true", 4) == 0;
#define STOP(...) return b->error = arena_printf("edit %d: %s", b->index, arena_printf(__VA_ARGS__)), false
    if (!path) STOP("`file` is required");
    path = plain_path(path);
    if (*path == '/' || strstr(path, "..") || strchr(path, '\\') || strchr(path, ':') || !ends_with(path, ".fact")) STOP("`%s` is not a .fact file of the project", path);
    /* A link could lead out of the project. */
    Buf there = {0};
    const char *slash = strrchr(path, '/');
    bool exists = read_file(path, &there), inside = exists ? os_inside_current(path) : !slash || os_inside_current(arena_strn(path, (size_t)(slash - path)));
    buf_free(&there);
    if (!inside) STOP(exists ? "`%s` is outside the project" : "the folder of `%s` does not exist", path);
    Change *c = NULL;
    for (int i = 0; i < b->changes.n; i++)
        if (strcmp(b->changes.v[i].path, path) == 0) c = &b->changes.v[i];
    if (!c) {
        Change new = {path, NULL};
        keep_push(b->changes, new);
        c = &b->changes.v[b->changes.n - 1];
    }
    if (source) {
        if (node) STOP("give `source` for a whole file, or `node`, and not both");
        c->text = source;
        return true;
    }
    int modes = (with != NULL) + (before != NULL) + (after != NULL) + delete;
    if (!node || modes != 1) STOP("give `source`, or `node` and one of `with`, `before`, `after` and `delete`");
    /* Each edit sees the ones before it. */
    Program *p = load_program(path, c->text);
    if (!p) STOP("cannot read `%s`: %s", path, strerror(errno));
    if (!p->root->parsed_ok) STOP("`%s` has syntax errors", path);
    check_program(p);
    Buf text = {0};
    const char *error = splice(p, with ? EDIT_REPLACE : before ? EDIT_BEFORE : after ? EDIT_AFTER : EDIT_DELETE, node, with ? with : before ? before : after ? after : "",
                               text_of(e, "expect_hash"), &text, NULL);
    if (error) {
        buf_free(&text);
        STOP("%s", error);
    }
    c->text = arena_strn(buf_str(&text), text.len);
    buf_free(&text);
#undef STOP
    return true;
}

int cmd_batch(const char *edits, size_t n, bool write, Buf *out) {
    while (n && strchr(" \t\r\n", *edits)) edits++, n--;
    if (!json_valid(edits, n) || !n || *edits != '[') return refuse(out, "the edits are a JSON array of objects");
    Batch b = {0};
    json_each(edits, n, batch_step, &b);
    if (b.error) return refuse(out, b.error);
    if (!b.changes.n) return refuse(out, "there are no edits");
    if (b.changes.n > 1024) return refuse(out, "at most 1024 files can change at once");
    buf_putc(out, '{');
    bool ok = project_change(&b.changes, write, out);
    buf_puts(out, "}\n");
    return ok ? 0 : 1;
}
