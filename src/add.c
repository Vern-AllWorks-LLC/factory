/* Factory: use files that others share.
 *
 * A package is a Factory file at an https address, with the files that it
 * imports beside or below it. They are copied into the project, so a build
 * never needs the network, and what is used can be read and is kept with the
 * rest. Nothing of a package runs when it is added. Since all authority is in
 * the signatures, what it may do can be told without running it.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include "add.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "net.h"
#include "os.h"
#include "query.h"

#define MAX_FILES 200
#define MAX_SIZE (1 << 20)

typedef struct {
    const char *path, *url, *text; /* `path` is relative to the package */
    size_t len;
} Item;

typedef struct {
    VEC(Item) v;
} Items;

static int refuse(Buf *out, const char *msg) {
    buf_puts(out, "{\"ok\":false,\"error\":");
    json_cstr(out, msg);
    buf_puts(out, "}\n");
    return 1;
}

static bool never(void *ctx) { return (void)ctx, false; }

/* Returns an error message, or NULL. */
static const char *fetch(const char *url, Item *item) {
    Header headers[] = {{"Accept", "text/plain, */*"}, {"User-Agent", "factory/" FACTORY_VERSION}};
    HttpCall c = {.method = "GET", .url = url, .headers = headers, .nheaders = 2, .body = "", .timeout_ms = 30000, .cancelled = never};
    HttpReply r = {0};
    const char *err = http_invalid(&c);
    if (!err) err = http_send(&c, &r);
    if (!err && r.status != 200) err = arena_printf("the answer has status %ld%s", r.status, r.status / 100 == 3 ? "; give the address that it leads to" : "");
    if (!err && r.body.len > MAX_SIZE) err = "the file is larger than 1 MB";
    if (!err && (utf8_count(buf_str(&r.body), r.body.len) < 0 || memchr(buf_str(&r.body), 0, r.body.len))) err = "this is not a text";
    if (!err) item->text = arena_strn(buf_str(&r.body), r.body.len), item->len = r.body.len;
    free(r.headers.v);
    buf_free(&r.body);
    return err ? arena_printf("%s: %s", url, err) : NULL;
}

static bool plain_name(const char *s) {
    if (*s < 'a' || *s > 'z') return false;
    for (; *s; s++)
        if (!((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '_')) return false;
    return true;
}

/* An imported path is used in an address and as a file, so it has to be plain in both. */
static bool plain_path(const char *s) {
    if (!*s || *s == '/' || strstr(s, "..") || strstr(s, "//") || strlen(s) > 200) return false;
    for (const char *c = s; *c; c++)
        if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || strchr("_-./", *c)) || (*c == '.' && (c == s || c[-1] == '/'))) return false;
    size_t n = strlen(s);
    return n > 5 && strcmp(s + n - 5, ".fact") == 0;
}

/* The program with the files fetched so far, and none from disk. */
static Program *load(Items *items) {
    SourceFile *files = arena(((size_t)items->v.n + 1) * sizeof *files);
    for (int i = 0; i < items->v.n; i++) files[i] = (SourceFile){.path = items->v.v[i].path, .text = items->v.v[i].text, .len = items->v.v[i].len};
    memory_files = files;
    memory_file_count = items->v.n;
    memory_files_only = true;
    Program *p = load_program(items->v.v[0].path, NULL);
    memory_files = NULL;
    memory_file_count = 0;
    memory_files_only = false;
    return p;
}

static const char *beside(const char *path, const char *import) {
    const char *slash = strrchr(path, '/');
    return slash ? arena_printf("%.*s/%s", (int)(slash - path), path, import) : import;
}

/* What the functions ask for, and what the security scan says. */
static void tell(Program *p, Buf *out) {
    bool asks[CAP_COUNT] = {0};
    buf_puts(out, ",\"functions\":[");
    bool first = true;
    for (int i = 0; i < p->mods.n; i++) {
        Module *m = p->mods.v[i];
        if (m == p->prelude) continue;
        for (int j = 0; j < m->decls.n; j++) {
            Decl *d = m->decls.v[j];
            if (d->kind != D_FN) continue;
            Buf caps = {0};
            for (int k = 0; k < d->params.n; k++) {
                Type *t = d->params.v[k].te->type;
                if (!t || t->kind != TY_CAP) continue;
                asks[t->cap] = true;
                buf_printf(&caps, "%s\"%s\"", caps.len ? "," : "", type_name(t));
            }
            if (m == p->root || caps.len) {
                Buf sig = {0};
                fmt_signature(&sig, d);
                buf_puts(out, first ? "{\"file\":" : ",{\"file\":");
                first = false;
                json_cstr(out, m->path);
                buf_puts(out, ",\"signature\":");
                json_cstr(out, buf_str(&sig));
                buf_printf(out, ",\"asks_for\":[%s]}", buf_str(&caps));
                buf_free(&sig);
            }
            buf_free(&caps);
        }
    }
    buf_puts(out, "],\"may_ask_for\":[");
    first = true;
    for (int c = 0; c < CAP_COUNT; c++)
        if (asks[c]) buf_printf(out, "%s\"%s\"", first ? "" : ",", cap_names[c]), first = false;
    buf_puts(out, "],\"security\":");
    security_json(p, out);
}

int cmd_add(const char *url, const char *name, bool write, Buf *out) {
    const char *slash = strrchr(url, '/');
    size_t n = strlen(url);
    bool local = strncmp(url, "http://127.0.0.1:", 17) == 0 || strncmp(url, "http://localhost:", 17) == 0;
    if (!local && strncmp(url, "https://", 8) != 0) return refuse(out, "the address must start with https://");
    if (n > 1000 || strpbrk(url, "?#@\\ ") || !slash || slash < url + 9 || !plain_path(slash + 1)) return refuse(out, "the address must end with the name of a .fact file, without `?` or `#`");
    if (!name) {
        char *own = arena_strn(slash + 1, strlen(slash + 1) - 5);
        for (char *c = own; *c; c++) *c = *c == '-' || *c == '.' ? '_' : *c >= 'A' && *c <= 'Z' ? (char)(*c + 32) : *c;
        name = own;
    }
    if (!plain_name(name)) return refuse(out, arena_printf("`%s` cannot be the name of an import; add one in lower_snake_case after the address", name));

    /* Fetch, look at the imports, and fetch those. */
    const char *base = arena_strn(url, (size_t)(slash + 1 - url));
    Items items = {0};
    Item root = {.path = slash + 1, .url = url};
    const char *err = fetch(url, &root);
    if (err) return refuse(out, err);
    keep_push(items.v, root);
    Program *p = NULL;
    for (bool more = true; more;) {
        more = false;
        p = load(&items);
        for (int i = 0; i < p->mods.n; i++) {
            Module *m = p->mods.v[i];
            for (int j = 0; m != p->prelude && j < m->imports.n; j++) {
                const char *path = beside(m->path, m->imports.v[j].path);
                bool known = false;
                for (int k = 0; k < items.v.n; k++) known |= strcmp(items.v.v[k].path, path) == 0;
                if (known || m->imports.v[j].mod) continue;
                if (!plain_path(path)) return refuse(out, arena_printf("`%s` imports `%s`, which is not a plain path", m->path, m->imports.v[j].path));
                if (items.v.n == MAX_FILES) return refuse(out, "the package has more than 200 files");
                Item next = {.path = path, .url = arena_printf("%s%s", base, path)};
                if ((err = fetch(next.url, &next))) return refuse(out, err);
                keep_push(items.v, next);
                more = true;
            }
        }
    }
    check_program(p);
    char hex[65];
    if (p->errors) {
        buf_puts(out, "{\"ok\":false,\"error\":\"the package has errors, perhaps because it was written for another version of Factory\",\"diagnostics\":");
        diags_json(p, out);
        buf_puts(out, "}\n");
        return 1;
    }

    /* Has it been added before? */
    const char *folder = arena_printf("packages/%s", name);
    bool same = true, there = false;
    Buf about = {0};
    buf_puts(&about, "{\n  \"url\": ");
    json_cstr(&about, url);
    buf_puts(&about, ",\n  \"files\": {");
    for (int i = 0; i < items.v.n; i++) {
        Buf old = {0};
        bool had = read_file(arena_printf("%s/%s", folder, items.v.v[i].path), &old);
        there |= had;
        same &= had && old.len == items.v.v[i].len && memcmp(buf_str(&old), items.v.v[i].text, old.len) == 0;
        buf_free(&old);
        sha256_hex(items.v.v[i].text, items.v.v[i].len, hex);
        buf_puts(&about, i ? ",\n    " : "\n    ");
        json_cstr(&about, items.v.v[i].path);
        buf_printf(&about, ": \"sha256:%s\"", hex);
    }
    buf_puts(&about, "\n  }\n}\n");
    if (write && !same) {
        bool ok = os_make_folder("packages") && os_make_folder(folder);
        for (int i = 0; ok && i < items.v.n; i++) {
            char *path = arena_printf("%s/%s", folder, items.v.v[i].path);
            for (char *c = path + strlen(folder) + 1; ok && *c; c++)
                if (*c == '/') *c = 0, ok = os_make_folder(path), *c = '/';
            ok = ok && write_file_atomic(path, items.v.v[i].text, items.v.v[i].len);
        }
        ok = ok && write_file_atomic(arena_printf("%s/package.json", folder), buf_str(&about), about.len);
        if (!ok) return buf_free(&about), refuse(out, arena_printf("cannot write to `%s`: %s", folder, strerror(errno)));
    }
    buf_free(&about);
    sha256_hex(items.v.v[0].text, items.v.v[0].len, hex);
    buf_printf(out, "{\"ok\":true,\"written\":%s,\"state\":\"%s\",\"import\":", write && !same ? "true" : "false", same ? "unchanged" : there ? "changed" : "new");
    json_cstr(out, arena_printf("import %s from \"%s/%s\" hash \"sha256:%s\";", name, folder, items.v.v[0].path, hex));
    buf_puts(out, ",\"files\":[");
    for (int i = 0; i < items.v.n; i++) {
        if (i) buf_putc(out, ',');
        json_cstr(out, items.v.v[i].path);
    }
    buf_putc(out, ']');
    tell(p, out);
    buf_puts(out, "}\n");
    return 0;
}
