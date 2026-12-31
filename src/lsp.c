/* Factory: a language server.
 *
 * The server keeps the text of open files and nothing else. Every request is
 * answered by a child process that loads and checks the program afresh, which
 * takes milliseconds, so no answer can be stale and no crash can end a session.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include "lsp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "os.h"
#include "query.h"

#define REQUEST_SECONDS 20
#define MAX_MESSAGE ((size_t)64 << 20)

typedef struct {
    const char *s;
    size_t n;
} Raw;

static bool member(Raw o, const char *key, Raw *out) { return json_member(o.s, o.n, key, &out->s, &out->n); }

/* Follow a path such as "textDocument.uri". */
static bool dig(Raw o, const char *path, Raw *out) {
    while (*path) {
        size_t n = strcspn(path, ".");
        if (!member(o, arena_strn(path, n), &o)) return false;
        path += n + (path[n] == '.');
    }
    *out = o;
    return true;
}

/* A string, or NULL. The length matters only for file contents. */
static char *text_at(Raw o, const char *path, size_t *len) {
    Raw r;
    Buf b = {0};
    if (!dig(o, path, &r) || !json_text(r.s, r.n, &b)) return buf_free(&b), NULL;
    char *s = arena_strn(buf_str(&b), b.len);
    if (len) *len = b.len;
    buf_free(&b);
    return s;
}

static int number_at(Raw o, const char *path) {
    Raw r;
    return dig(o, path, &r) ? atoi(arena_strn(r.s, r.n < 12 ? r.n : 12)) : -1;
}

/* ---- file names ---- */

static const char *path_of(const char *uri) {
    if (!uri || strncmp(uri, "file://", 7) != 0) return NULL;
    Buf b = {0};
    for (const char *c = uri + 7; *c; c++) {
        unsigned v;
        if (*c == '%' && sscanf(c + 1, "%2x", &v) == 1 && v) buf_putc(&b, (char)v), c += 2;
        else buf_putc(&b, *c);
    }
    char *s = arena_strn(buf_str(&b), b.len);
    buf_free(&b);
#ifdef _WIN32
    if (s[0] == '/' && s[1] && s[2] == ':') s++; /* file:///C:/x */
#endif
    return s;
}

static void put_uri(Buf *b, const char *path) {
    Buf u = {0};
    buf_puts(&u, "file://");
    if (path[0] && path[1] == ':') buf_putc(&u, '/');
    for (const char *c = path; *c; c++) {
        bool plain = (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || strchr("/-._~:", *c);
        if (plain) buf_putc(&u, *c);
        else buf_printf(&u, "%%%02X", (unsigned char)*c);
    }
    json_cstr(b, buf_str(&u));
    buf_free(&u);
}

/* ---- positions: lines, and UTF-16 units within them ---- */

static int units(unsigned char c) { return c >= 0xf0 ? 2 : (c & 0xc0) == 0x80 ? 0 : 1; }

static int offset_of(Module *m, int line, int character) {
    int i = 0;
    for (; line > 0 && i < m->len; i++) line -= m->src[i] == '\n';
    while (i < m->len && m->src[i] != '\n' && character > 0) {
        character -= units((unsigned char)m->src[i++]);
        while (i < m->len && ((unsigned char)m->src[i] & 0xc0) == 0x80) i++;
    }
    return i;
}

static void put_position(Buf *b, Module *m, int off) {
    int line = 0, start = 0, n = 0;
    for (int i = 0; i < off && i < m->len; i++)
        if (m->src[i] == '\n') line++, start = i + 1;
    for (int i = start; i < off && i < m->len; i++) n += units((unsigned char)m->src[i]);
    buf_printf(b, "{\"line\":%d,\"character\":%d}", line, n);
}

static void put_range(Buf *b, Module *m, int start, int end) {
    buf_puts(b, "{\"start\":");
    put_position(b, m, start);
    buf_puts(b, ",\"end\":");
    put_position(b, m, end);
    buf_putc(b, '}');
}

static void put_location(Buf *b, Module *m, int start, int end) {
    buf_puts(b, "{\"uri\":");
    put_uri(b, m->path);
    buf_puts(b, ",\"range\":");
    put_range(b, m, start, end);
    buf_putc(b, '}');
}

/* ---- what is under the cursor ---- */

typedef struct {
    int at;
    Decl *decl;  /* a declaration, used or declared here */
    Decl *owner; /* or a local of this function */
    int slot;
    Expr *e;     /* the smallest expression */
    int size;
    Decl *in;    /* the declaration around the cursor */
} Spot;

static void spot_ref(void *ctx, Decl *t, int start, int end) {
    Spot *s = ctx;
    if (start <= s->at && s->at <= end && end > start) s->decl = t;
}

static void spot_node(void *ctx, Node *n) {
    Spot *s = ctx;
    if (n->start > s->at || n->end < s->at) return;
    if (n->d) {
        s->in = n->d;
        if (n->d->name_start <= s->at && s->at <= n->d->name_end) s->decl = n->d;
    }
    if (n->e && n->e->type && n->end - n->start <= s->size) s->e = n->e, s->size = n->end - n->start;
}

/* Where locals are introduced. */
typedef struct {
    int slot, start, end;
} Binding;
typedef VEC(Binding) Bindings;

static void bind(Bindings *b, int slot, int start, int end) {
    Binding x = {slot, start, end};
    if (slot >= 0) vec_push(*b, x);
}

/* Names in a pattern have no recorded place, so look for them in the text. */
static void bind_arm(Bindings *b, Module *m, Arm *a) {
    int at = a->start;
    while (at < a->end && m->src[at] != '(') at++;
    for (int i = 0; i < a->nbinds; i++) {
        int n = (int)strlen(a->binds[i]);
        for (at++; at < a->end && (m->src[at] == ' ' || m->src[at] == ',' || m->src[at] == '\n'); at++) {}
        if (at + n <= a->end && memcmp(m->src + at, a->binds[i], (size_t)n) == 0) bind(b, a->slots[i], at, at + n);
        at += n;
    }
}

static void bind_expr(Bindings *b, Expr *e) {
    if (e->kind == E_PARALLEL) bind(b, e->index, e->name_start, e->name_end);
    for (int i = 0; i < e->nargs; i++) bind_expr(b, e->args[i]);
}

static void bind_block(Bindings *b, Module *m, Block *blk) {
    for (int i = 0; i < blk->n; i++) {
        Stmt *s = blk->v[i];
        if (s->name) bind(b, s->slot, s->name_start, s->name_end);
        if (s->e) bind_expr(b, s->e);
        bind_block(b, m, &s->body);
        bind_block(b, m, &s->els);
        for (int j = 0; j < s->arms.n; j++) {
            bind_arm(b, m, s->arms.v[j]);
            bind_block(b, m, &s->arms.v[j]->body);
        }
    }
}

static Bindings bindings_of(Decl *d) {
    Bindings b = {0};
    if (d->kind != D_FN && d->kind != D_TEST) return b;
    for (int i = 0; i < d->params.n; i++)
        bind(&b, i, d->params.v[i].start, d->params.v[i].start + (int)strlen(d->params.v[i].name));
    bind_block(&b, d->mod, &d->body);
    return b;
}

static Spot find_spot(Module *m, int at) {
    Spot s = {.at = at, .slot = -1, .size = m->len + 1};
    visit_nodes(m, spot_node, &s);
    for (int i = 0; i < m->decls.n; i++) visit_refs(m->decls.v[i], spot_ref, &s);
    if (s.decl) return s;
    if (s.e && s.e->kind == E_LOCAL) s.owner = s.in, s.slot = s.e->index;
    if (!s.in || s.owner) return s;
    Bindings b = bindings_of(s.in);
    for (int i = 0; i < b.n; i++)
        if (b.v[i].start <= at && at <= b.v[i].end) s.owner = s.in, s.slot = b.v[i].slot;
    free(b.v);
    return s;
}

typedef struct {
    Module *m;
    int start, end;
} Place;

typedef struct {
    Decl *want, *in;
    int slot;
    bool declaration;
    VEC(Place) v;
} Places;

static void add_place(Places *p, Module *m, int start, int end) {
    for (int i = 0; i < p->v.n; i++)
        if (p->v.v[i].m == m && p->v.v[i].start == start) return;
    Place x = {m, start, end};
    if (end > start) vec_push(p->v, x);
}

static void place_ref(void *ctx, Decl *t, int start, int end) {
    Places *p = ctx;
    if (t == p->want) add_place(p, p->in->mod, start, end);
}

static void place_local(void *ctx, Node *n) {
    Places *p = ctx;
    if (n->e && n->e->kind == E_LOCAL && n->e->index == p->slot) add_place(p, p->in->mod, n->start, n->end);
}

/* Every mention of what is at the spot, in the files of this program. */
static Places places_of(Program *prog, Spot *s, bool declaration) {
    Places p = {.want = s->decl, .slot = s->slot};
    if (s->decl) {
        if (declaration) add_place(&p, s->decl->mod, s->decl->name_start, s->decl->name_end);
        for (int i = 1; i < prog->mods.n; i++)
            for (int j = 0; j < prog->mods.v[i]->decls.n; j++) {
                p.in = prog->mods.v[i]->decls.v[j];
                visit_refs(p.in, place_ref, &p);
            }
    } else if (s->owner) {
        p.in = s->owner;
        Bindings b = bindings_of(s->owner);
        for (int i = 0; i < b.n; i++)
            if (b.v[i].slot == s->slot && (declaration || i > 0)) add_place(&p, s->owner->mod, b.v[i].start, b.v[i].end);
        free(b.v);
        visit_decl_nodes(s->owner, place_local, &p);
    }
    return p;
}

/* ---- requests ---- */

typedef struct {
    Program *p;
    Module *m;
    Raw params;
    Buf *out;
} Request;

static Spot request_spot(Request *r) {
    return find_spot(r->m, offset_of(r->m, number_at(r->params, "position.line"), number_at(r->params, "position.character")));
}

static void put_comments(Buf *b, Comments *c) {
    if (c->n) buf_puts(b, "\n\n");
    for (int i = 0; i < c->n; i++) buf_printf(b, "%s%s", i ? " " : "", c->v[i]);
}

static void hover(Request *r) {
    Spot s = request_spot(r);
    Buf t = {0};
    const Builtin *b = s.e ? s.e->builtin : NULL;
    if (s.decl) {
        buf_puts(&t, "```factory\n");
        fmt_signature(&t, s.decl);
        while (t.len && t.p[t.len - 1] == '\n') t.len--;
        buf_puts(&t, "\n```");
        put_comments(&t, &s.decl->comments);
    } else if (b && s.at <= s.e->name_end) {
        buf_printf(&t, "```factory\n%s\n```\n\n%s", b->sig, b->doc);
    } else if (s.e) {
        buf_printf(&t, "```factory\n%s\n```", type_name(s.e->type));
    } else if (s.owner) {
        Places p = places_of(r->p, &s, false);
        free(p.v.v);
        buf_puts(&t, "a local name");
    }
    if (!t.len) {
        buf_puts(r->out, "null");
    } else {
        buf_puts(r->out, "{\"contents\":{\"kind\":\"markdown\",\"value\":");
        json_str(r->out, buf_str(&t), t.len);
        buf_puts(r->out, "}}");
    }
    buf_free(&t);
}

static void definition(Request *r) {
    Spot s = request_spot(r);
    if (s.decl && s.decl->mod != r->p->prelude) {
        put_location(r->out, s.decl->mod, s.decl->name_start, s.decl->name_end);
        return;
    }
    if (s.owner) {
        Bindings b = bindings_of(s.owner);
        for (int i = 0; i < b.n; i++)
            if (b.v[i].slot == s.slot) {
                put_location(r->out, s.owner->mod, b.v[i].start, b.v[i].end);
                free(b.v);
                return;
            }
        free(b.v);
    }
    buf_puts(r->out, "null");
}

static void references(Request *r) {
    Spot s = request_spot(r);
    Raw with;
    bool declaration = !dig(r->params, "context.includeDeclaration", &with) || with.s[0] == 't';
    Places p = places_of(r->p, &s, declaration);
    buf_putc(r->out, '[');
    for (int i = 0; i < p.v.n; i++) {
        if (i) buf_putc(r->out, ',');
        put_location(r->out, p.v.v[i].m, p.v.v[i].start, p.v.v[i].end);
    }
    buf_putc(r->out, ']');
    free(p.v.v);
}

static int by_place(const void *a, const void *b) {
    const Place *x = a, *y = b;
    return x->m != y->m ? (x->m < y->m ? -1 : 1) : x->start - y->start;
}

/* Returns an error message, or NULL. */
static const char *rename_symbol(Request *r) {
    Spot s = request_spot(r);
    char *to = text_at(r->params, "newName", NULL);
    if (!s.decl && !s.owner) return "there is nothing to rename here";
    if (s.decl && (s.decl->mod == r->p->prelude || s.decl->kind == D_TEST)) return "this name cannot be changed";
    if (r->p->errors) return "repair the errors in the program first";
    bool type = s.decl && s.decl->kind <= D_REFINE, ok = to && *to;
    for (const char *c = to; ok && *c; c++) {
        bool upper = *c >= 'A' && *c <= 'Z', lower = (*c >= 'a' && *c <= 'z') || *c == '_', digit = *c >= '0' && *c <= '9';
        ok = c == to ? (type ? upper : lower) : upper || lower || digit;
    }
    if (!ok) return type ? "a type is named in UpperCamelCase" : "this is named in lower_snake_case";
    Places p = places_of(r->p, &s, true);
    if (p.v.n) qsort(p.v.v, (size_t)p.v.n, sizeof *p.v.v, by_place);
    /* Try it on every file, so that a clash is found before anything changes. */
    SourceFile *files = arena((size_t)(memory_file_count + r->p->mods.n) * sizeof *files);
    int nfiles = 0;
    Buf edits = {0};
    for (int i = 0; i < p.v.n;) {
        Module *m = p.v.v[i].m;
        Buf text = {0};
        int pos = 0, first = i;
        if (edits.len) buf_putc(&edits, ',');
        put_uri(&edits, m->path);
        buf_puts(&edits, ":[");
        for (; i < p.v.n && p.v.v[i].m == m; i++) {
            buf_puts(&edits, i > first ? ",{\"range\":" : "{\"range\":");
            put_range(&edits, m, p.v.v[i].start, p.v.v[i].end);
            buf_puts(&edits, ",\"newText\":");
            json_cstr(&edits, to);
            buf_putc(&edits, '}');
            buf_putn(&text, m->src + pos, (size_t)(p.v.v[i].start - pos));
            buf_puts(&text, to);
            pos = p.v.v[i].end;
        }
        buf_putc(&edits, ']');
        buf_putn(&text, m->src + pos, (size_t)(m->len - pos));
        files[nfiles++] = (SourceFile){m->path, arena_strn(buf_str(&text), text.len), text.len};
        buf_free(&text);
    }
    free(p.v.v);
    /* The changed files come first, so they win over the open ones. */
    for (int i = 0; i < memory_file_count; i++) files[nfiles++] = memory_files[i];
    memory_files = files;
    memory_file_count = nfiles;
    Program *after = load_program(r->m->path, NULL);
    if (after) check_program(after);
    if (!after || after->errors) {
        buf_free(&edits);
        return after ? arena_printf("the new name does not work: %s", after->diags.v[0]->message) : "the file cannot be read";
    }
    buf_printf(r->out, "{\"changes\":{%s}}", buf_str(&edits));
    buf_free(&edits);
    return NULL;
}

static void symbols(Request *r) {
    /* SymbolKind: struct, enum, class, constant, function, method */
    static const int kinds[] = {23, 10, 5, 14, 12, 6};
    buf_putc(r->out, '[');
    for (int i = 0; i < r->m->decls.n; i++) {
        Decl *d = r->m->decls.v[i];
        buf_puts(r->out, i ? ",{\"name\":" : "{\"name\":");
        json_cstr(r->out, *d->name ? d->name : "test");
        buf_printf(r->out, ",\"kind\":%d,\"range\":", kinds[d->kind]);
        put_range(r->out, r->m, d->start, d->end);
        buf_puts(r->out, ",\"selectionRange\":");
        put_range(r->out, r->m, d->name_start, d->name_end);
        buf_putc(r->out, '}');
    }
    buf_putc(r->out, ']');
}

static void formatting(Request *r) {
    if (!r->m->parsed_ok) {
        buf_puts(r->out, "null");
        return;
    }
    Buf t = {0};
    fmt_module(&t, r->m);
    buf_putc(r->out, '[');
    if (t.len != (size_t)r->m->len || memcmp(buf_str(&t), r->m->src, t.len) != 0) {
        buf_puts(r->out, "{\"range\":");
        put_range(r->out, r->m, 0, r->m->len);
        buf_puts(r->out, ",\"newText\":");
        json_str(r->out, buf_str(&t), t.len);
        buf_putc(r->out, '}');
    }
    buf_putc(r->out, ']');
    buf_free(&t);
}

static void code_actions(Request *r) {
    int from = offset_of(r->m, number_at(r->params, "range.start.line"), number_at(r->params, "range.start.character"));
    int to = offset_of(r->m, number_at(r->params, "range.end.line"), number_at(r->params, "range.end.character"));
    bool first = true;
    buf_putc(r->out, '[');
    for (int i = 0; i < r->p->diags.n; i++) {
        Diag *d = r->p->diags.v[i];
        if (d->mod != r->m || d->start > to || d->end < from) continue;
        for (int j = 0; j < d->fixes.n; j++) {
            Fix *f = &d->fixes.v[j];
            buf_puts(r->out, first ? "{\"title\":" : ",{\"title\":");
            first = false;
            json_cstr(r->out, f->title);
            buf_printf(r->out, ",\"kind\":\"quickfix\",\"isPreferred\":%s,\"edit\":{\"changes\":{",
                       f->kind == FIX_MACHINE ? "true" : "false");
            put_uri(r->out, r->m->path);
            buf_puts(r->out, ":[{\"range\":");
            put_range(r->out, r->m, f->start, f->end);
            buf_puts(r->out, ",\"newText\":");
            json_cstr(r->out, f->text);
            buf_puts(r->out, "}]}}}");
        }
    }
    buf_putc(r->out, ']');
}

static void item(Buf *b, bool *first, const char *label, int kind, const char *detail, const char *doc) {
    buf_puts(b, *first ? "{\"label\":" : ",{\"label\":");
    *first = false;
    json_cstr(b, label);
    buf_printf(b, ",\"kind\":%d", kind);
    if (detail) {
        buf_puts(b, ",\"detail\":");
        json_cstr(b, detail);
    }
    if (doc) {
        buf_puts(b, ",\"documentation\":");
        json_cstr(b, doc);
    }
    buf_putc(b, '}');
}

static void decl_items(Buf *b, bool *first, Module *m) {
    for (int i = 0; i < m->decls.n; i++) {
        Decl *d = m->decls.v[i];
        if (d->kind == D_TEST) continue;
        Buf sig = {0};
        fmt_signature(&sig, d);
        char *text = arena_strn(buf_str(&sig), sig.len);
        text[strcspn(text, "\n")] = 0;
        item(b, first, d->name, d->kind == D_FN ? 3 : d->kind == D_CONST ? 21 : 22, text, NULL);
        buf_free(&sig);
    }
}

static void completion(Request *r) {
    int at = offset_of(r->m, number_at(r->params, "position.line"), number_at(r->params, "position.character"));
    const char *s = r->m->src;
    while (at > 0 && ((s[at - 1] >= 'a' && s[at - 1] <= 'z') || (s[at - 1] >= 'A' && s[at - 1] <= 'Z') || s[at - 1] == '_' ||
                      (s[at - 1] >= '0' && s[at - 1] <= '9')))
        at--;
    bool first = true;
    buf_putc(r->out, '[');
    if (at > 0 && s[at - 1] == '.') {
        int end = --at;
        while (at > 0 && ((s[at - 1] >= 'a' && s[at - 1] <= 'z') || s[at - 1] == '_' || (s[at - 1] >= '0' && s[at - 1] <= '9'))) at--;
        const char *ns = intern(s + at, (size_t)(end - at));
        for (int i = 0; i < B_COUNT; i++)
            if (builtins[i].ns == ns) item(r->out, &first, builtins[i].name, 3, builtins[i].sig, builtins[i].doc);
        for (int i = 0; i < r->m->imports.n; i++)
            if (r->m->imports.v[i].alias == ns && r->m->imports.v[i].mod) decl_items(r->out, &first, r->m->imports.v[i].mod);
    } else {
        static const char *const words[] = {"let", "var", "set", "if", "else", "while", "for", "in", "match", "return", "expect",
                                            "try", "hole", "parallel", "requires", "ensures", "invariant", "decreases", "within",
                                            "fn", "foreign", "record", "enum", "type", "const", "test", "import", "true", "false", "unit",
                                            "Int", "Float", "Bool", "Text", "Bytes", "Unit", "List", "Map", "Option", "Result",
                                            "Some", "None", "Ok", "Err"};
        decl_items(r->out, &first, r->m);
        decl_items(r->out, &first, r->p->prelude);
        for (int i = 0; i < B_COUNT; i++)
            if (i == 0 || builtins[i].ns != builtins[i - 1].ns) item(r->out, &first, builtins[i].ns, 9, NULL, NULL);
        for (int i = 0; i < r->m->imports.n; i++) item(r->out, &first, r->m->imports.v[i].alias, 9, r->m->imports.v[i].path, NULL);
        for (size_t i = 0; i < sizeof words / sizeof *words; i++) item(r->out, &first, words[i], 14, NULL, NULL);
    }
    buf_putc(r->out, ']');
}

static void send(Buf *body) {
    printf("Content-Length: %zu\r\n\r\n", body->len);
    fwrite(buf_str(body), 1, body->len, stdout);
    fflush(stdout);
}

static void publish(const char *path, bool open) {
    Buf b = {0};
    buf_puts(&b, "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\",\"params\":{\"uri\":");
    put_uri(&b, path);
    buf_puts(&b, ",\"diagnostics\":[");
    Program *p = open ? load_program(path, NULL) : NULL;
    if (p) check_program(p);
    bool first = true;
    for (int i = 0; p && i < p->diags.n; i++) {
        Diag *d = p->diags.v[i];
        int start = d->start, end = d->end;
        const char *message = d->message;
        if (d->mod != p->root) {
            /* Trouble in an imported file is shown where it is imported. */
            if (d->sev != SEV_ERROR || !p->root->imports.n) continue;
            Import *im = &p->root->imports.v[0];
            for (int j = 0; j < p->root->imports.n; j++)
                if (p->root->imports.v[j].mod == d->mod) im = &p->root->imports.v[j];
            start = im->start;
            end = im->end;
            message = arena_printf("%s: %s", d->mod->path, d->message);
        }
        buf_puts(&b, first ? "{\"range\":" : ",{\"range\":");
        first = false;
        put_range(&b, p->root, start, end);
        buf_printf(&b, ",\"severity\":%d,\"code\":\"%s\",\"source\":\"factory\",\"message\":",
                   d->sev == SEV_ERROR ? 1 : d->sev == SEV_WARNING ? 2 : 3, d->code);
        json_cstr(&b, message);
        buf_putc(&b, '}');
    }
    buf_puts(&b, "]}}");
    send(&b);
    buf_free(&b);
}

/* ---- the session ---- */

typedef struct {
    const char *method;
    void (*fn)(Request *);
} Handler;

static const Handler handlers[] = {
    {"textDocument/hover", hover},           {"textDocument/definition", definition},
    {"textDocument/references", references}, {"textDocument/documentSymbol", symbols},
    {"textDocument/formatting", formatting}, {"textDocument/codeAction", code_actions},
    {"textDocument/completion", completion}, {"textDocument/rename", NULL},
};

static void begin(Buf *b, Raw id) { buf_printf(b, "{\"jsonrpc\":\"2.0\",\"id\":%.*s,", (int)id.n, id.s); }

static void send_error(Raw id, int code, const char *msg) {
    Buf b = {0};
    begin(&b, id);
    buf_printf(&b, "\"error\":{\"code\":%d,\"message\":", code);
    json_cstr(&b, msg);
    buf_puts(&b, "}}");
    send(&b);
    buf_free(&b);
}

static void answer(const Handler *h, Raw id, Raw params) {
    const char *path = path_of(text_at(params, "textDocument.uri", NULL));
    Program *p = path ? load_program(path, NULL) : NULL;
    if (!p) {
        send_error(id, -32602, "the file cannot be read");
        return;
    }
    check_program(p);
    Buf out = {0}, b = {0};
    Request r = {p, p->root, params, &out};
    const char *error = NULL;
    if (h->fn) h->fn(&r);
    else error = rename_symbol(&r);
    if (error) {
        send_error(id, -32803, error); /* RequestFailed */
    } else {
        begin(&b, id);
        buf_printf(&b, "\"result\":%s}", buf_str(&out));
        send(&b);
    }
    buf_free(&out);
    buf_free(&b);
}

/* Do the work in a child process. Returns false if it did not finish. The child
 * gets all it needs on its standard input, as one JSON object. */
static bool in_child(const Handler *h, Raw id, Raw params, const char *path, bool open) {
    Buf b = {0};
    buf_puts(&b, "{\"files\":[");
    for (int i = 0; i < memory_file_count; i++) {
        buf_puts(&b, i ? ",{\"path\":" : "{\"path\":");
        json_cstr(&b, memory_files[i].path);
        buf_puts(&b, ",\"text\":");
        json_str(&b, memory_files[i].text, memory_files[i].len);
        buf_putc(&b, '}');
    }
    buf_printf(&b, "],\"id\":%.*s,\"params\":%.*s", (int)id.n, id.s, (int)params.n, params.s);
    if (h) buf_printf(&b, ",\"method\":\"%s\"", h->method);
    if (path) {
        buf_puts(&b, ",\"path\":");
        json_cstr(&b, path);
    }
    if (open) buf_puts(&b, ",\"open\":true");
    buf_putc(&b, '}');
    const char *self = os_self();
    char *argv[] = {arena_printf("%s", self ? self : "factory"), arena_printf("lsp-worker"), NULL};
    OsCommand c = {.argv = argv, .input = buf_str(&b), .input_len = b.len, .timeout_ms = REQUEST_SECONDS * 1000,
                   .max_output = MAX_MESSAGE * 4};
    OsResult r = {0};
    bool ok = os_run(&c, &r) == NULL && r.status == 0;
    if (ok) {
        fwrite(buf_str(&r.out), 1, r.out.len, stdout);
        fflush(stdout);
    }
    buf_free(&b);
    buf_free(&r.out);
    buf_free(&r.err);
    return ok;
}

int lsp_worker(void) {
    Buf b = {0};
    char tmp[65536];
    size_t n;
    while ((n = fread(tmp, 1, sizeof tmp, stdin)) > 0) buf_putn(&b, tmp, n);
    Raw msg = {buf_str(&b), b.len}, list, item, id = {"null", 4}, params = {"{}", 2}, open;
    VEC(SourceFile) files = {0};
    if (!json_valid(msg.s, msg.n) || !member(msg, "files", &list)) return 2;
    for (int i = 0; json_item(list.s, list.n, i, &item.s, &item.n); i++) {
        SourceFile f = {0};
        f.path = text_at(item, "path", NULL);
        f.text = text_at(item, "text", &f.len);
        if (f.path && f.text) vec_push(files, f);
    }
    memory_files = files.v;
    memory_file_count = files.n;
    member(msg, "id", &id);
    member(msg, "params", &params);
    char *method = text_at(msg, "method", NULL), *path = text_at(msg, "path", NULL);
    for (size_t i = 0; method && i < sizeof handlers / sizeof *handlers; i++)
        if (strcmp(handlers[i].method, method) == 0) answer(&handlers[i], id, params);
    if (!method && path) publish(path, member(msg, "open", &open));
    return 0;
}

/* Read one message. Returns false at the end of input. */
static bool receive(Buf *body) {
    char header[256];
    size_t length = 0;
    body->len = 0;
    for (;;) {
        if (!fgets(header, sizeof header, stdin)) return false;
        if (strcmp(header, "\r\n") == 0 || strcmp(header, "\n") == 0) break;
        unsigned long long n;
        if (sscanf(header, "Content-Length: %llu", &n) == 1) length = (size_t)n;
    }
    if (length > MAX_MESSAGE) return false;
    char tmp[65536];
    while (body->len < length) {
        size_t want = length - body->len;
        size_t n = fread(tmp, 1, want < sizeof tmp ? want : sizeof tmp, stdin);
        if (!n) return false;
        buf_putn(body, tmp, n);
    }
    buf_str(body);
    return true;
}

typedef struct {
    char *path, *text;
    size_t len;
} Open;

static struct {
    VEC(Open) v;
} documents;

/* The open files, as the loader sees them. */
static void share_documents(void) {
    static SourceFile *files;
    files = xrealloc(files, (size_t)(documents.v.n + 1) * sizeof *files);
    for (int i = 0; i < documents.v.n; i++)
        files[i] = (SourceFile){documents.v.v[i].path, documents.v.v[i].text, documents.v.v[i].len};
    memory_files = files;
    memory_file_count = documents.v.n;
}

static char *copy(const char *s, size_t n) {
    char *c = xmalloc(n + 1);
    memcpy(c, s, n);
    c[n] = 0;
    return c;
}

static void change_document(const char *path, const char *text, size_t len) {
    int i = 0;
    while (i < documents.v.n && strcmp(documents.v.v[i].path, path) != 0) i++;
    if (i < documents.v.n) {
        free(documents.v.v[i].text);
        if (text) {
            documents.v.v[i].text = copy(text, len);
            documents.v.v[i].len = len;
        } else {
            free(documents.v.v[i].path);
            documents.v.v[i] = documents.v.v[--documents.v.n];
        }
    } else if (text) {
        Open o = {copy(path, strlen(path)), copy(text, len), len};
        vec_push(documents.v, o);
    }
    share_documents();
}

static const char capabilities[] =
    "\"result\":{\"capabilities\":{\"positionEncoding\":\"utf-16\",\"textDocumentSync\":1,\"hoverProvider\":true,"
    "\"definitionProvider\":true,\"referencesProvider\":true,\"documentSymbolProvider\":true,"
    "\"documentFormattingProvider\":true,\"renameProvider\":true,\"codeActionProvider\":{\"codeActionKinds\":[\"quickfix\"]},"
    "\"completionProvider\":{\"triggerCharacters\":[\".\"]}},\"serverInfo\":{\"name\":\"factory\",\"version\":\"" FACTORY_VERSION
    "\"}}}";

/* What a notification says about a file: its path, and its new text or NULL. */
static void notice(const char *method, Raw params) {
    const char *path = path_of(text_at(params, "textDocument.uri", NULL));
    size_t len = 0;
    char *text = NULL;
    if (!path) return;
    if (strcmp(method, "textDocument/didOpen") == 0) {
        text = text_at(params, "textDocument.text", &len);
    } else if (strcmp(method, "textDocument/didChange") == 0) {
        Raw changes, last;
        if (!dig(params, "contentChanges", &changes)) return;
        for (int i = 0; json_item(changes.s, changes.n, i, &last.s, &last.n); i++) text = text_at(last, "text", &len);
        if (!text) return;
    } else if (strcmp(method, "textDocument/didClose") != 0) {
        return;
    }
    change_document(path, text, len);
    in_child(NULL, (Raw){"null", 4}, params, path, text != NULL);
    /* Files that import this one may have changed for better or worse. */
    for (int i = 0; i < documents.v.n; i++)
        if (strcmp(documents.v.v[i].path, path) != 0) in_child(NULL, (Raw){"null", 4}, params, documents.v.v[i].path, true);
}

/* Returns false when the session is over. */
static bool handle(Raw msg, bool *stopped) {
    Raw id = {"null", 4}, params = {"{}", 2};
    if (utf8_count(msg.s, msg.n) < 0 || !json_valid(msg.s, msg.n)) {
        send_error(id, -32700, "the message is not valid JSON");
        return true;
    }
    char *method = text_at(msg, "method", NULL);
    bool request = member(msg, "id", &id);
    member(msg, "params", &params);
    if (!method) return true; /* a reply, though nothing was asked */
    if (strcmp(method, "exit") == 0) return false;
    if (!request) {
        notice(method, params);
        return true;
    }
    if (strcmp(method, "initialize") == 0 || strcmp(method, "shutdown") == 0) {
        Buf b = {0};
        begin(&b, id);
        *stopped = method[0] == 's';
        buf_puts(&b, *stopped ? "\"result\":null}" : capabilities);
        send(&b);
        buf_free(&b);
        return true;
    }
    const Handler *h = NULL;
    for (size_t i = 0; i < sizeof handlers / sizeof *handlers; i++)
        if (strcmp(handlers[i].method, method) == 0) h = &handlers[i];
    if (!h) send_error(id, -32601, "there is no such method");
    else if (!in_child(h, id, params, NULL, true)) send_error(id, -32603, "the request did not finish");
    return true;
}

int serve_lsp(void) {
    Buf body = {0};
    bool stopped = false, more = true;
    while (more && receive(&body)) {
        /* What one message needs is gone when it has been answered. */
        Heap *heap = heap_new(NULL), *before = heap_use(heap);
        more = handle((Raw){body.p, body.len}, &stopped);
        heap_use(before);
        heap_free(heap);
    }
    buf_free(&body);
    return stopped ? 0 : 1;
}
