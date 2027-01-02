/* Factory: JSON encoding, validation and schemas driven by types.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include "json.h"
#include "maps.h"

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ---- which types have a JSON form ---- */

static const char *unsupported_in(Type *t, Decl **seen, int *nseen);

static const char *unsupported_fields(Params *ps, Decl **seen, int *nseen) {
    for (int i = 0; i < ps->n; i++) {
        const char *why = unsupported_in(ps->v[i].te->type, seen, nseen);
        if (why) return why;
    }
    return NULL;
}

static const char *unsupported_in(Type *t, Decl **seen, int *nseen) {
    switch (t->kind) {
    case TY_CAP: return "capabilities cannot be stored";
    case TY_VAR: return "the type is not known inside a generic; convert it where the type is known";
    case TY_OPTION: {
        /* None is null, so the content must never be null itself. */
        Type *u = t->a;
        while (u->kind == TY_NAMED && u->decl->kind == D_REFINE) u = u->decl->te->type;
        if (u->kind == TY_OPTION || u->kind == TY_UNIT)
            return "an Option of an Option or Unit would be ambiguous";
        return unsupported_in(t->a, seen, nseen);
    }
    case TY_LIST: return unsupported_in(t->a, seen, nseen);
    case TY_RESULT:
    case TY_MAP: {
        const char *why = unsupported_in(t->a, seen, nseen);
        return why ? why : unsupported_in(t->b, seen, nseen);
    }
    case TY_NAMED: {
        Decl *d = t->decl;
        for (int i = 0; i < *nseen; i++)
            if (seen[i] == d) return NULL;
        if (*nseen == 256) return "it mentions too many types";
        seen[(*nseen)++] = d;
        if (d->kind == D_REFINE) return unsupported_in(d->te->type, seen, nseen);
        const char *why = unsupported_fields(&d->params, seen, nseen);
        for (int i = 0; !why && i < d->variants.n; i++)
            why = unsupported_fields(&d->variants.v[i].fields, seen, nseen);
        return why;
    }
    default: return NULL;
    }
}

const char *json_unsupported(Type *t) {
    Decl *seen[256];
    int n = 0;
    return unsupported_in(t, seen, &n);
}

/* ---- encoding ---- */

static void encode_fields(Interp *in, Buf *b, Value v, Params *ps) {
    buf_putc(b, '{');
    for (int i = 0; i < ps->n; i++) {
        if (i) buf_putc(b, ',');
        json_cstr(b, ps->v[i].name);
        buf_putc(b, ':');
        json_encode(in, b, variant_field(v, i), ps->v[i].te->type);
    }
    buf_putc(b, '}');
}

void json_encode(Interp *in, Buf *b, Value v, Type *t) {
    guard_stack(in);
    charge(in, 1);
    if (b->len > in->max_mem)
        raise_fault(in, "memory_limit", NULL, 0, 0, "JSON text is larger than the memory limit");
    switch (t->kind) {
    case TY_UNIT: buf_puts(b, "null"); break;
    case TY_BOOL: buf_puts(b, v.u.i ? "true" : "false"); break;
    case TY_INT: buf_printf(b, "%lld", (long long)v.u.i); break;
    case TY_FLOAT: format_float(b, v.u.f); break;
    case TY_TEXT: json_str(b, v.u.o->u.s, (size_t)v.u.o->n); break;
    case TY_BYTES:
        buf_putc(b, '"');
        base64_encode(b, v.u.o->u.s, (size_t)v.u.o->n);
        buf_putc(b, '"');
        break;
    case TY_LIST:
        buf_putc(b, '[');
        for (int64_t i = 0; i < v.u.o->n; i++) {
            if (i) buf_putc(b, ',');
            json_encode(in, b, list_item(v.u.o, i), t->a);
        }
        buf_putc(b, ']');
        break;
    case TY_MAP:
        buf_putc(b, '{');
        for (MapPlace at = {0, 0};;) {
            bool first = !at.block && !at.i;
            Value *e = map_next(v.u.o, &at);
            if (!e) break;
            if (!first) buf_putc(b, ',');
            if (t->a->kind == TY_INT) buf_printf(b, "\"%lld\"", (long long)e[0].u.i);
            else json_encode(in, b, e[0], t->a);
            buf_putc(b, ':');
            json_encode(in, b, e[1], t->b);
        }
        buf_putc(b, '}');
        break;
    case TY_OPTION:
        if (value_tag(v) == 0) buf_puts(b, "null");
        else json_encode(in, b, variant_field(v, 0), t->a);
        break;
    case TY_RESULT: {
        bool err = value_tag(v) == 1;
        buf_puts(b, err ? "{\"Err\":" : "{\"Ok\":");
        json_encode(in, b, variant_field(v, 0), err ? t->b : t->a);
        buf_putc(b, '}');
        break;
    }
    case TY_NAMED: {
        Decl *d = t->decl;
        if (d->kind == D_REFINE) {
            json_encode(in, b, v, d->te->type);
        } else if (d->kind == D_RECORD) {
            encode_fields(in, b, v, &d->params);
        } else {
            Variant *var = &d->variants.v[value_tag(v)];
            if (var->fields.n == 0) {
                json_cstr(b, var->name);
            } else {
                buf_putc(b, '{');
                json_cstr(b, var->name);
                buf_putc(b, ':');
                encode_fields(in, b, v, &var->fields);
                buf_putc(b, '}');
            }
        }
        break;
    }
    default: buf_puts(b, "null");
    }
}

/* ---- scanning ---- */

#define MAX_JSON_DEPTH 200

typedef struct {
    const char *s;
    size_t n, i;
    int depth;
    Buf *error;
    Buf path;
    Interp *in;
} Scan;

static bool fail(Scan *s, const char *msg) {
    if (s->error && s->error->len == 0)
        buf_printf(s->error, "$%s: %s", buf_str(&s->path), msg);
    return false;
}

static void space(Scan *s) {
    while (s->i < s->n && strchr(" \t\r\n", s->s[s->i]) && s->s[s->i]) s->i++;
}

static bool eat(Scan *s, char c) {
    space(s);
    if (s->i >= s->n || s->s[s->i] != c) return false;
    s->i++;
    return true;
}

static bool eat_word(Scan *s, const char *w) {
    size_t k = strlen(w);
    space(s);
    if (s->n - s->i < k || memcmp(s->s + s->i, w, k) != 0) return false;
    s->i += k;
    return true;
}

static int hex4(Scan *s) {
    int v = 0;
    if (s->n - s->i < 4) return -1;
    for (int k = 0; k < 4; k++) {
        char c = s->s[s->i++];
        int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
                : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) return -1;
        v = v * 16 + d;
    }
    return v;
}

static bool scan_string(Scan *s, Buf *out) {
    if (!eat(s, '"')) return fail(s, "expected a string");
    while (s->i < s->n) {
        unsigned char c = (unsigned char)s->s[s->i++];
        if (c == '"') return true;
        if (c < 0x20) return fail(s, "control character in a string");
        if (c != '\\') {
            buf_putc(out, (char)c);
            continue;
        }
        if (s->i >= s->n) break;
        c = (unsigned char)s->s[s->i++];
        const char *from = "\"\\/bfnrt", *to = "\"\\/\b\f\n\r\t", *at = c ? strchr(from, c) : NULL;
        if (at) {
            buf_putc(out, to[at - from]);
            continue;
        }
        int hi = c == 'u' ? hex4(s) : -1;
        if (hi < 0) return fail(s, "bad escape in a string");
        uint32_t cp = (uint32_t)hi;
        if (hi >= 0xd800 && hi < 0xdc00) {
            int lo = -1;
            if (s->n - s->i >= 6 && s->s[s->i] == '\\' && s->s[s->i + 1] == 'u') {
                s->i += 2;
                lo = hex4(s);
            }
            if (lo < 0xdc00 || lo > 0xdfff) return fail(s, "unpaired surrogate in a string");
            cp = 0x10000 + (((uint32_t)hi - 0xd800) << 10) + ((uint32_t)lo - 0xdc00);
        }
        char enc[4];
        int k = utf8_encode(cp, enc);
        if (!k) return fail(s, "unpaired surrogate in a string");
        buf_putn(out, enc, (size_t)k);
    }
    return fail(s, "unterminated string");
}

/* Scan a number token; sets *whole when it has no fraction or exponent. */
static bool scan_number(Scan *s, const char **start, size_t *len, bool *whole) {
    space(s);
    size_t i = s->i, b = i;
    const char *p = s->s;
#define DIGIT (i < s->n && p[i] >= '0' && p[i] <= '9')
    if (i < s->n && p[i] == '-') i++;
    if (!DIGIT) return fail(s, "expected a number");
    if (p[i] == '0') {
        i++;
        if (DIGIT) return fail(s, "a number has a leading zero");
    }
    while (DIGIT) i++;
    *whole = true;
    if (i < s->n && p[i] == '.') {
        *whole = false;
        i++;
        if (!DIGIT) return fail(s, "malformed number");
        while (DIGIT) i++;
    }
    if (i < s->n && (p[i] == 'e' || p[i] == 'E')) {
        *whole = false;
        i++;
        if (i < s->n && (p[i] == '+' || p[i] == '-')) i++;
        if (!DIGIT) return fail(s, "malformed number");
        while (DIGIT) i++;
    }
#undef DIGIT
    *start = p + b;
    *len = i - b;
    s->i = i;
    return true;
}

static bool skip_value(Scan *s) {
    if (++s->depth > MAX_JSON_DEPTH) return fail(s, "nesting is too deep");
    bool ok = false;
    space(s);
    char c = s->i < s->n ? s->s[s->i] : 0;
    if (c == '{' || c == '[') {
        char close = c == '{' ? '}' : ']';
        s->i++;
        ok = eat(s, close);
        while (!ok) {
            if (c == '{') {
                Buf k = {0};
                bool good = scan_string(s, &k) && eat(s, ':');
                buf_free(&k);
                if (!good) return fail(s, "malformed object");
            }
            if (!skip_value(s)) return false;
            if (eat(s, close)) ok = true;
            else if (!eat(s, ',')) return fail(s, "expected `,`");
        }
    } else if (c == '"') {
        Buf k = {0};
        ok = scan_string(s, &k);
        buf_free(&k);
    } else if (eat_word(s, "true") || eat_word(s, "false") || eat_word(s, "null")) {
        ok = true;
    } else {
        const char *p;
        size_t n;
        bool whole;
        ok = scan_number(s, &p, &n, &whole);
    }
    s->depth--;
    return ok;
}

bool json_member(const char *src, size_t n, const char *key, const char **val, size_t *vn) {
    Scan s = {.s = src, .n = n};
    if (!eat(&s, '{')) return false;
    while (!eat(&s, '}')) {
        Buf k = {0};
        bool ok = scan_string(&s, &k) && eat(&s, ':');
        bool hit = ok && strcmp(buf_str(&k), key) == 0;
        buf_free(&k);
        if (!ok) return false;
        space(&s);
        size_t from = s.i;
        if (!skip_value(&s)) return false;
        if (hit) {
            *val = src + from;
            *vn = s.i - from;
            return true;
        }
        eat(&s, ',');
    }
    return false;
}

void json_each(const char *src, size_t n, bool (*fn)(void *, const char *, size_t, const char *, size_t), void *ctx) {
    Scan s = {.s = src, .n = n};
    bool object = eat(&s, '{');
    if ((!object && !eat(&s, '[')) || eat(&s, object ? '}' : ']')) return;
    do {
        const char *key = NULL;
        size_t kn = 0;
        if (object) {
            Buf k = {0};
            space(&s);
            size_t at = s.i;
            bool ok = scan_string(&s, &k);
            buf_free(&k);
            key = src + at;
            kn = s.i - at;
            if (!ok || !eat(&s, ':')) return;
        }
        space(&s);
        size_t from = s.i;
        if (!skip_value(&s) || !fn(ctx, key, kn, src + from, s.i - from)) return;
    } while (eat(&s, ','));
}

bool json_entry(const char *src, size_t n, int index, const char **key, size_t *kn, const char **val, size_t *vn) {
    Scan s = {.s = src, .n = n};
    if (!eat(&s, '{') || eat(&s, '}')) return false;
    for (int i = 0;; i++) {
        Buf k = {0};
        space(&s);
        size_t at = s.i;
        bool ok = scan_string(&s, &k);
        size_t end = s.i;
        buf_free(&k);
        if (!ok || !eat(&s, ':')) return false;
        space(&s);
        size_t from = s.i;
        if (!skip_value(&s)) return false;
        if (i == index) {
            *key = src + at;
            *kn = end - at;
            *val = src + from;
            *vn = s.i - from;
            return true;
        }
        if (!eat(&s, ',')) return false;
    }
}

bool json_item(const char *src, size_t n, int index, const char **val, size_t *vn) {
    Scan s = {.s = src, .n = n};
    if (!eat(&s, '[') || eat(&s, ']')) return false;
    for (int i = 0;; i++) {
        space(&s);
        size_t from = s.i;
        if (!skip_value(&s)) return false;
        if (i == index) return *val = src + from, *vn = s.i - from, true;
        if (!eat(&s, ',')) return false;
    }
}

bool json_text(const char *src, size_t n, Buf *out) {
    Scan s = {.s = src, .n = n};
    return scan_string(&s, out);
}

bool json_valid(const char *src, size_t n) {
    Scan s = {.s = src, .n = n};
    if (!skip_value(&s)) return false;
    space(&s);
    return s.i == n;
}

/* ---- decoding ---- */

static bool decode(Scan *s, Type *t, Value *out);

/* An object whose keys are the field names. Fills agg's fields. */
static bool decode_fields(Scan *s, Params *ps, Obj *agg) {
    if (!eat(s, '{')) return fail(s, "expected an object");
    bool *seen = xmalloc((size_t)ps->n + 1);
    memset(seen, 0, (size_t)ps->n + 1);
    bool ok = true, done = eat(s, '}');
    while (ok && !done) {
        Buf key = {0};
        ok = scan_string(s, &key);
        int f = -1;
        for (int i = 0; ok && i < ps->n; i++)
            if (strlen(ps->v[i].name) == key.len && memcmp(ps->v[i].name, buf_str(&key), key.len) == 0) f = i;
        size_t mark = s->path.len;
        if (ok) buf_printf(&s->path, ".%s", buf_str(&key));
        if (ok && f < 0) ok = fail(s, "unknown field");
        else if (ok && seen[f]) ok = fail(s, "repeated field");
        if (ok && !eat(s, ':')) ok = fail(s, "expected `:`");
        if (ok) {
            seen[f] = true;
            ok = decode(s, ps->v[f].te->type, &agg->u.v[f]);
        }
        s->path.len = mark;
        if (s->path.p) s->path.p[mark] = 0;
        buf_free(&key);
        if (ok) {
            done = eat(s, '}');
            if (!done && !eat(s, ',')) ok = fail(s, "expected `,` or `}`");
        }
    }
    for (int i = 0; ok && i < ps->n; i++) {
        if (seen[i]) continue;
        if (ps->v[i].te->type->kind == TY_OPTION) agg->u.v[i] = v_tag(0);
        else ok = fail(s, arena_printf("missing field `%s`", ps->v[i].name));
    }
    free(seen);
    return ok;
}

static bool decode_text(Scan *s, Value *out) {
    Buf b = {0};
    bool ok = scan_string(s, &b);
    if (ok && utf8_count(buf_str(&b), b.len) < 0) ok = fail(s, "invalid UTF-8 in a string");
    if (ok) *out = new_text(s->in, buf_str(&b), b.len);
    buf_free(&b);
    return ok;
}

static bool parse_int(const char *p, size_t n, int64_t *out) {
    char tmp[32];
    if (n == 0 || n >= sizeof tmp) return false;
    memcpy(tmp, p, n);
    tmp[n] = 0;
    char *end;
    errno = 0;
    long long v = strtoll(tmp, &end, 10);
    if (errno || *end) return false;
    *out = v;
    return true;
}

static bool decode_map(Scan *s, Type *t, Value *out) {
    Interp *in = s->in;
    if (!eat(s, '{')) return fail(s, "expected an object");
    *out = new_map(in);
    if (eat(s, '}')) return true;
    for (;;) {
        Value key, val = v_unit();
        if (!decode_text(s, &key)) return false;
        size_t mark = s->path.len;
        buf_printf(&s->path, ".%s", key.u.o->u.s);
        bool ok = true;
        if (t->a->kind == TY_INT) {
            int64_t k;
            ok = parse_int(key.u.o->u.s, (size_t)key.u.o->n, &k) || fail(s, "key is not an Int");
            decref(in, key);
            key = v_int(ok ? k : 0);
        }
        if (ok && !eat(s, ':')) ok = fail(s, "expected `:`");
        if (ok) ok = decode(s, t->b, &val);
        int64_t before = out->u.o->n;
        if (ok) {
            map_put(in, out->u.o, key, val);
            if (out->u.o->n == before) ok = fail(s, "repeated key");
        } else {
            decref(in, key);
        }
        s->path.len = mark;
        if (s->path.p) s->path.p[mark] = 0;
        if (!ok) return false;
        if (eat(s, '}')) return true;
        if (!eat(s, ',')) return fail(s, "expected `,` or `}`");
    }
}

static bool decode_enum(Scan *s, Decl *d, Value *out) {
    space(s);
    Buf name = {0};
    bool object = eat(s, '{');
    bool ok = scan_string(s, &name);
    int tag = -1;
    for (int i = 0; ok && i < d->variants.n; i++)
        if (strcmp(d->variants.v[i].name, buf_str(&name)) == 0) tag = i;
    buf_free(&name);
    if (!ok) return false;
    if (tag < 0) return fail(s, arena_printf("not a variant of %s", d->name));
    Params *ps = &d->variants.v[tag].fields;
    if (object != (ps->n > 0))
        return fail(s, ps->n ? "this variant is an object with its fields" : "this variant is a plain string");
    if (!object) return *out = v_tag(tag), true;
    *out = new_agg(s->in, tag, ps->n);
    if (!eat(s, ':')) return fail(s, "expected `:`");
    if (!decode_fields(s, ps, out->u.o)) return false;
    return eat(s, '}') || fail(s, "expected `}`");
}

static bool decode_inner(Scan *s, Type *t, Value *out) {
    Interp *in = s->in;
    switch (t->kind) {
    case TY_UNIT: return eat_word(s, "null") || fail(s, "expected null");
    case TY_BOOL:
        if (eat_word(s, "true")) return *out = v_bool(true), true;
        if (eat_word(s, "false")) return *out = v_bool(false), true;
        return fail(s, "expected true or false");
    case TY_INT:
    case TY_FLOAT: {
        const char *p;
        size_t n;
        bool whole;
        if (!scan_number(s, &p, &n, &whole)) return false;
        if (t->kind == TY_INT) {
            int64_t v;
            if (!whole || !parse_int(p, n, &v)) return fail(s, "expected a whole number in the Int range");
            return *out = v_int(v), true;
        }
        Buf text = {0};
        buf_putn(&text, p, n);
        double d = strtod(buf_str(&text), NULL);
        buf_free(&text);
        if (!isfinite(d)) return fail(s, "number is out of range");
        return *out = v_float(d), true;
    }
    case TY_TEXT: return decode_text(s, out);
    case TY_BYTES: {
        Buf text = {0}, data = {0};
        bool ok = scan_string(s, &text);
        if (ok && !base64_decode(&data, buf_str(&text), text.len)) ok = fail(s, "expected padded base64");
        if (ok) *out = new_bytes(in, buf_str(&data), data.len);
        buf_free(&text);
        buf_free(&data);
        return ok;
    }
    case TY_LIST: {
        if (!eat(s, '[')) return fail(s, "expected an array");
        *out = new_list(in, 0);
        if (eat(s, ']')) return true;
        for (;;) {
            Value item = v_unit();
            size_t mark = s->path.len;
            buf_printf(&s->path, "[%lld]", (long long)out->u.o->n);
            bool ok = decode(s, t->a, &item);
            s->path.len = mark;
            s->path.p[mark] = 0;
            if (!ok) return false;
            list_push(in, out->u.o, item);
            if (eat(s, ']')) return true;
            if (!eat(s, ',')) return fail(s, "expected `,` or `]`");
        }
    }
    case TY_MAP: return decode_map(s, t, out);
    case TY_OPTION: {
        if (eat_word(s, "null")) return *out = v_tag(0), true;
        Value v = v_unit();
        if (!decode(s, t->a, &v)) return false;
        return *out = v_some(in, v), true;
    }
    case TY_RESULT: {
        Buf key = {0};
        bool ok = eat(s, '{') && scan_string(s, &key) && eat(s, ':');
        int tag = !ok ? -1 : strcmp(buf_str(&key), "Ok") == 0 ? 0 : strcmp(buf_str(&key), "Err") == 0 ? 1 : -1;
        buf_free(&key);
        if (tag < 0) return fail(s, "expected {\"Ok\": ...} or {\"Err\": ...}");
        *out = new_agg(in, tag, 1);
        return decode(s, tag ? t->b : t->a, &out->u.o->u.v[0]) && (eat(s, '}') || fail(s, "expected `}`"));
    }
    case TY_NAMED: {
        Decl *d = t->decl;
        if (d->kind == D_ENUM) return decode_enum(s, d, out);
        if (d->kind == D_RECORD) {
            *out = new_agg(in, 0, d->params.n);
            return decode_fields(s, &d->params, out->u.o);
        }
        if (!decode(s, d->te->type, out)) return false;
        if (refinement_holds(in, d, *out)) return true;
        Buf cond = {0};
        fmt_expr(&cond, d->e);
        fail(s, arena_printf("not a valid %s: requires %s", d->name, buf_str(&cond)));
        buf_free(&cond);
        return false;
    }
    default: return fail(s, "unsupported type");
    }
}

/* On failure *out is released and reset. */
static bool decode(Scan *s, Type *t, Value *out) {
    *out = v_unit();
    guard_stack(s->in);
    charge(s->in, 1);
    if (++s->depth > MAX_JSON_DEPTH) return fail(s, "nesting is too deep");
    bool ok = decode_inner(s, t, out);
    s->depth--;
    if (!ok) {
        decref(s->in, *out);
        *out = v_unit();
    }
    return ok;
}

bool json_decode(Interp *in, const char *src, size_t n, Type *t, Value *out, Buf *error) {
    Scan s = {.s = src, .n = n, .in = in, .error = error};
    bool ok = decode(&s, t, out);
    space(&s);
    if (ok && s.i < n) {
        ok = fail(&s, "text after the end of the value");
        decref(in, *out);
        *out = v_unit();
    }
    buf_free(&s.path);
    return ok;
}

/* ---- JSON Schema ---- */

typedef VEC(Decl *) Decls;

static void schema(Buf *b, Type *t, Decls *defs);

/* Types of the same name from different modules get distinct definitions. */
static const char *def_name(Decls *defs, Decl *d) {
    int same = 0;
    for (int i = 0; i < defs->n && defs->v[i] != d; i++) same += defs->v[i]->name == d->name;
    return same ? arena_printf("%s_%d", d->name, same + 1) : d->name; /* so do instances of a generic */
}

static void put_comments(Buf *b, Comments *c) {
    if (!c->n) return;
    Buf text = {0};
    for (int i = 0; i < c->n; i++) buf_printf(&text, "%s%s", i ? " " : "", c->v[i]);
    buf_puts(b, ",\"description\":");
    json_str(b, buf_str(&text), text.len);
    buf_free(&text);
}

static void schema_fields(Buf *b, Params *ps, Decls *defs) {
    buf_puts(b, "{\"type\":\"object\",\"properties\":{");
    bool first = true;
    for (int i = 0; i < ps->n; i++) {
        if (ps->v[i].te->type->kind == TY_CAP) continue;
        if (!first) buf_putc(b, ',');
        first = false;
        json_cstr(b, ps->v[i].name);
        buf_putc(b, ':');
        size_t at = b->len;
        schema(b, ps->v[i].te->type, defs);
        if (ps->v[i].comments.n && b->p[at] == '{') {
            b->len--;
            put_comments(b, &ps->v[i].comments);
            buf_putc(b, '}');
        }
    }
    buf_puts(b, "},\"required\":[");
    first = true;
    for (int i = 0; i < ps->n; i++) {
        TypeKind k = ps->v[i].te->type->kind;
        if (k == TY_CAP || k == TY_OPTION) continue;
        if (!first) buf_putc(b, ',');
        first = false;
        json_cstr(b, ps->v[i].name);
    }
    buf_puts(b, "],\"additionalProperties\":false}");
}

/* {"type":"object","properties":{KEY:...},"required":[KEY],...} */
static void single_key(Buf *b, const char *key, Type *t, Params *ps, Decls *defs) {
    buf_puts(b, "{\"type\":\"object\",\"properties\":{");
    json_cstr(b, key);
    buf_putc(b, ':');
    if (ps) schema_fields(b, ps, defs);
    else schema(b, t, defs);
    buf_puts(b, "},\"required\":[");
    json_cstr(b, key);
    buf_puts(b, "],\"additionalProperties\":false}");
}

static void schema(Buf *b, Type *t, Decls *defs) {
    switch (t->kind) {
    case TY_BOOL: buf_puts(b, "{\"type\":\"boolean\"}"); break;
    case TY_INT: buf_puts(b, "{\"type\":\"integer\"}"); break;
    case TY_FLOAT: buf_puts(b, "{\"type\":\"number\"}"); break;
    case TY_TEXT: buf_puts(b, "{\"type\":\"string\"}"); break;
    case TY_BYTES: buf_puts(b, "{\"type\":\"string\",\"contentEncoding\":\"base64\"}"); break;
    case TY_LIST:
        buf_puts(b, "{\"type\":\"array\",\"items\":");
        schema(b, t->a, defs);
        buf_putc(b, '}');
        break;
    case TY_MAP:
        buf_puts(b, "{\"type\":\"object\",\"additionalProperties\":");
        schema(b, t->b, defs);
        buf_putc(b, '}');
        break;
    case TY_OPTION:
        buf_puts(b, "{\"anyOf\":[");
        schema(b, t->a, defs);
        buf_puts(b, ",{\"type\":\"null\"}]}");
        break;
    case TY_RESULT:
        buf_puts(b, "{\"oneOf\":[");
        single_key(b, "Ok", t->a, NULL, defs);
        buf_putc(b, ',');
        single_key(b, "Err", t->b, NULL, defs);
        buf_puts(b, "]}");
        break;
    case TY_NAMED: {
        bool known = false;
        for (int i = 0; i < defs->n; i++) known |= defs->v[i] == t->decl;
        if (!known) vec_push(*defs, t->decl);
        buf_printf(b, "{\"$ref\":\"#/$defs/%s\"}", def_name(defs, t->decl));
        break;
    }
    default: buf_puts(b, "{\"type\":\"null\"}");
    }
}

static void schema_decl(Buf *b, Decl *d, Decls *defs) {
    if (d->kind == D_RECORD) {
        schema_fields(b, &d->params, defs);
    } else if (d->kind == D_REFINE) {
        Buf cond = {0};
        fmt_expr(&cond, d->e);
        schema(b, d->te->type, defs);
        b->len--;
        buf_puts(b, ",\"description\":");
        json_cstr(b, arena_printf("where %s", buf_str(&cond)));
        buf_putc(b, '}');
        buf_free(&cond);
        return;
    } else {
        buf_puts(b, "{\"oneOf\":[");
        for (int i = 0; i < d->variants.n; i++) {
            Variant *v = &d->variants.v[i];
            if (i) buf_putc(b, ',');
            if (v->fields.n) {
                single_key(b, v->name, NULL, &v->fields, defs);
            } else {
                buf_puts(b, "{\"const\":");
                json_cstr(b, v->name);
                buf_putc(b, '}');
            }
        }
        buf_puts(b, "]}");
    }
    b->len--;
    put_comments(b, &d->comments);
    buf_putc(b, '}');
}

/* Reopen the object just written and append the definitions it refers to. */
static void add_defs(Buf *b, Decls *defs) {
    if (!defs->n) return;
    b->len--;
    buf_puts(b, ",\"$defs\":{");
    for (int i = 0; i < defs->n; i++) {
        if (i) buf_putc(b, ',');
        json_cstr(b, def_name(defs, defs->v[i]));
        buf_putc(b, ':');
        schema_decl(b, defs->v[i], defs);
    }
    buf_puts(b, "}}");
    free(defs->v);
}

void json_schema_params(Buf *b, Params *ps) {
    Decls defs = {0};
    schema_fields(b, ps, &defs);
    add_defs(b, &defs);
}

void json_schema_type(Buf *b, Type *t) {
    Decls defs = {0};
    schema(b, t, &defs);
    add_defs(b, &defs);
}
