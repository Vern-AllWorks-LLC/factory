/* Factory: the interface for host programs, described in factory.h.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#define FACTORY_BUILDING
#include "factory.h"

#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "foreign.h"
#include "host.h"
#include "json.h"
#include "query.h"

#define CALL_STACK ((size_t)256 << 20)

struct factory_program {
    Heap *heap;
    Program *p;
    Buf diagnostics, schema;
    factory_callback callback;
    void *context;
};

const char *factory_version(void) { return FACTORY_VERSION; }

static char *copy_text(Buf *b) {
    char *s = xmalloc(b->len + 1);
    memcpy(s, buf_str(b), b->len + 1);
    buf_free(b);
    return s;
}

void factory_free(char *text) { free(text); }

/* ---- a thread with room to recurse ---- */

typedef struct {
    void (*fn)(void *);
    void *arg;
    size_t stack;
    uintptr_t limit;
} Deep;

static void *deep_thread(void *arg) {
    Deep *d = arg;
    char here;
    d->limit = (uintptr_t)&here - (d->stack - d->stack / 8);
    main_stack_limit = d->limit;
    d->fn(d->arg);
    return NULL;
}

/* Threads of host programs often have small stacks. */
static bool start_deep(Deep *d, pthread_t *t) {
    static const size_t sizes[] = {CALL_STACK, CALL_STACK / 8, 0};
    for (int i = 0; sizes[i]; i++) {
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        d->stack = sizes[i];
        bool ok = pthread_attr_setstacksize(&attr, d->stack) == 0 && pthread_create(t, &attr, deep_thread, d) == 0;
        pthread_attr_destroy(&attr);
        if (ok) return true;
    }
    return false;
}

/* ---- loading ---- */

typedef struct {
    factory_program *fp;
    const char *path, *text;
    const char *modules;
} Load;

static void load_failed(factory_program *fp, const char *message) {
    buf_puts(&fp->diagnostics, "[{\"severity\":\"error\",\"code\":\"IMPORT_FAILED\",\"message\":");
    json_cstr(&fp->diagnostics, message);
    buf_puts(&fp->diagnostics, "}]");
}

static void load(void *arg) {
    Load *l = arg;
    factory_program *fp = l->fp;
    heap_use(fp->heap);
    VEC(SourceFile) files = {0};
    if (l->text) {
        SourceFile root = {l->path, l->text, strlen(l->text)};
        vec_push(files, root);
        const char *k, *v;
        size_t kn, vn;
        size_t n = l->modules ? strlen(l->modules) : 0;
        if (l->modules && !json_valid(l->modules, n)) {
            load_failed(fp, "`modules` is not valid JSON");
            return;
        }
        for (int i = 0; l->modules && json_entry(l->modules, n, i, &k, &kn, &v, &vn); i++) {
            Buf name = {0}, text = {0};
            if (json_text(k, kn, &name) && json_text(v, vn, &text)) {
                SourceFile f = {arena_strn(buf_str(&name), name.len), arena_strn(buf_str(&text), text.len), text.len};
                vec_push(files, f);
            }
            buf_free(&name);
            buf_free(&text);
        }
        memory_files = files.v;
        memory_file_count = files.n;
        memory_files_only = true;
    }
    errno = 0;
    Program *p = load_program(l->path, NULL);
    if (!p) {
        load_failed(fp, arena_printf("cannot read `%s`: %s", l->path, strerror(errno)));
    } else {
        check_program(p);
        diags_json(p, &fp->diagnostics);
        if (!p->errors) {
            fp->p = p;
            cmd_schema(p, NULL, &fp->schema);
            while (fp->schema.len && fp->schema.p[fp->schema.len - 1] == '\n') fp->schema.p[--fp->schema.len] = 0;
        }
    }
    free(files.v);
}

static factory_program *load_with(const char *path, const char *text, const char *modules) {
    factory_program *fp = xmalloc(sizeof *fp);
    memset(fp, 0, sizeof *fp);
    fp->heap = heap_new(NULL);
    Load l = {fp, path, text, modules};
    Deep d = {.fn = load, .arg = &l};
    pthread_t t;
    if (start_deep(&d, &t)) pthread_join(t, NULL);
    else load_failed(fp, "cannot start a thread");
    if (!fp->schema.len) buf_puts(&fp->schema, "[]");
    return fp;
}

factory_program *factory_load_file(const char *path) { return load_with(path ? path : "", NULL, NULL); }
factory_program *factory_load_text(const char *name, const char *text, const char *modules) {
    return load_with(name && *name ? name : "program.fact", text ? text : "", modules);
}

void factory_unload(factory_program *fp) {
    if (!fp) return;
    heap_free(fp->heap);
    buf_free(&fp->diagnostics);
    buf_free(&fp->schema);
    free(fp);
}

int factory_ok(const factory_program *fp) { return fp->p != NULL; }
const char *factory_diagnostics(const factory_program *fp) { return fp->diagnostics.p; }
const char *factory_schema(const factory_program *fp) { return fp->schema.p; }

void factory_set_host(factory_program *fp, factory_callback callback, void *context) {
    fp->callback = callback;
    fp->context = context;
}

/* ---- calls ---- */

struct factory_reply {
    Buf text;
    bool answered, ok;
};

void factory_reply_ok(factory_reply *r, const char *json) {
    r->text.len = 0;
    buf_puts(&r->text, json ? json : "null");
    r->answered = r->ok = true;
}

void factory_reply_error(factory_reply *r, const char *message) {
    r->text.len = 0;
    buf_puts(&r->text, message ? message : "failed");
    r->answered = true;
    r->ok = false;
}

/* The evaluator runs on a thread of its own, while the caller's thread waits
 * and serves callbacks. Many languages allow calls into them only from a
 * thread they know. */
typedef struct {
    factory_program *fp;
    const char *function, *arguments, *options;
    factory_callback callback;
    void *context;
    Heap *heap;
    Buf answer;
    pthread_mutex_t lock;
    pthread_cond_t changed;
    bool finished;
    /* A callback waiting to be served. */
    bool asking, answered;
    const char *ask_function, *ask_arguments;
    factory_reply reply;
} Call;

/* Called by the evaluator, or by one of its tasks. */
static bool ask_host(void *ctx, const char *function, const char *arguments, Buf *out) {
    Call *c = ctx;
    pthread_mutex_lock(&c->lock);
    while (c->asking) pthread_cond_wait(&c->changed, &c->lock);
    c->asking = true;
    c->answered = false;
    c->ask_function = function;
    c->ask_arguments = arguments;
    pthread_cond_broadcast(&c->changed);
    while (!c->answered) pthread_cond_wait(&c->changed, &c->lock);
    bool ok = c->reply.ok;
    *out = c->reply.text;
    memset(&c->reply, 0, sizeof c->reply);
    c->asking = false;
    pthread_cond_broadcast(&c->changed);
    pthread_mutex_unlock(&c->lock);
    return ok;
}

static void refuse(Call *c, const char *kind, const char *message) {
    c->answer.len = 0;
    buf_printf(&c->answer, "{\"ok\":false,\"error\":{\"kind\":\"%s\",\"message\":", kind);
    json_cstr(&c->answer, message);
    buf_puts(&c->answer, "}}");
}

typedef struct {
    const char *s;
    size_t n;
} Raw;

static char *raw_text(Raw r) {
    Buf b = {0};
    char *s = json_text(r.s, r.n, &b) && strlen(buf_str(&b)) == b.len ? arena_strn(b.p, b.len) : NULL;
    buf_free(&b);
    return s;
}

/* Read the options into the host and the limits. Returns an error message or NULL. */
static const char *read_options(Call *c, Host *h, Interp *in, Cancel *limit, const char **record, const char **replay) {
    const char *o = c->options, *k;
    size_t n = o ? strlen(o) : 0, kn;
    if (!o) return NULL;
    if (!json_valid(o, n) || o[strspn(o, " \t\r\n")] != '{') return "the options are not a JSON object";
    Raw v;
    for (int i = 0; json_entry(o, n, i, &k, &kn, &v.s, &v.n); i++) {
        const char *name = raw_text((Raw){k, kn}), *text = v.s[0] == '"' ? raw_text(v) : NULL, *bad = NULL;
        bool yes = v.n == 4 && memcmp(v.s, "true", 4) == 0;
        if (!name) return "an option has a name that is not valid";
        const char *number = arena_strn(v.s, v.n);
        char *end;
        errno = 0;
        unsigned long long value = strtoull(number, &end, 10);
        bool numeric = *number >= '0' && *number <= '9' && !*end && !errno;
#define IS(x) (strcmp(name, x) == 0)
        if (IS("allow_read") || IS("allow_write")) {
            bool read = IS("allow_read");
            Folder **f = read ? &h->read_folder : &h->write_folder;
            if (!text) return arena_printf("`%s` is the path of a folder", name);
            if (!(*f = os_open_folder(text, &bad))) return arena_printf("cannot open folder `%s`: %s", text, bad);
            h->granted[read ? CAP_FILE_READ : CAP_FILE_WRITE] = true;
        } else if (IS("allow_env") || IS("allow_net") || IS("allow_run")) {
            Raw item;
            if (v.s[0] != '[') return arena_printf("`%s` is a list of names", name);
            for (int j = 0; json_item(v.s, v.n, j, &item.s, &item.n); j++) {
                const char *s = raw_text(item);
                if (!s || !*s) return arena_printf("`%s` is a list of names", name);
                if (IS("allow_env")) vec_push(h->env_names, s);
                else if (IS("allow_net")) vec_push(h->hosts, s);
                else vec_push(h->programs, s);
            }
            h->granted[IS("allow_env") ? CAP_ENV : IS("allow_net") ? CAP_NET : CAP_PROCESS] = true;
        } else if (IS("allow_clock") || IS("allow_random")) {
            h->granted[IS("allow_clock") ? CAP_CLOCK : CAP_RANDOM] = yes;
        } else if (IS("max_steps") || IS("max_memory") || IS("max_time") || IS("seed")) {
            if (!numeric || (!IS("seed") && value == 0) || value > UINT64_MAX / 2) return arena_printf("`%s` is a number above zero", name);
            if (IS("max_steps")) in->max_steps = value;
            else if (IS("max_memory")) in->max_mem = value > 1u << 20 ? (size_t)1 << 40 : (size_t)value << 20;
            else if (IS("seed")) h->seeded = true, h->seed = value;
            else limit->deadline = os_monotonic_ms() + (int64_t)(value > 1u << 31 ? 1u << 31 : value), in->cancel = limit;
        } else if (IS("input")) {
            Buf b = {0};
            if (v.s[0] != '"' || !json_text(v.s, v.n, &b)) return "`input` is text";
            h->input = arena_strn(buf_str(&b), b.len);
            h->input_len = b.len;
            buf_free(&b);
        } else if (IS("record") || IS("replay")) {
            if (!text) return arena_printf("`%s` is the path of a file", name);
            *(IS("record") ? record : replay) = text;
        } else {
            return arena_printf("there is no option `%s`", name);
        }
#undef IS
    }
    return NULL;
}

typedef struct {
    Call *c;
    Decl *d;
    Value args[16];
    Buf error;
    Buf result;
} Entry;

/* Decode the arguments and run the function. */
static void enter(Interp *in, void *arg) {
    Entry *e = arg;
    const char *json = e->c->arguments;
    size_t n = strlen(json);
    int params = e->d->params.n;
    for (int i = 0; i < params; i++) {
        Param *p = &e->d->params.v[i];
        Type *t = p->te->type;
        const char *v;
        size_t vn;
        if (t->kind == TY_CAP) {
            e->args[i] = new_cap(in, t->cap, "");
        } else if (json_member(json, n, p->name, &v, &vn)) {
            if (json_decode(in, v, vn, t, &e->args[i], &e->error)) continue;
            Buf b = {0};
            buf_printf(&b, "argument `%s`: %s", p->name, buf_str(&e->error));
            buf_free(&e->error);
            e->error = b;
            return;
        } else if (t->kind == TY_OPTION) {
            e->args[i] = v_tag(0);
        } else {
            buf_printf(&e->error, "argument `%s` is missing", p->name);
            return;
        }
    }
    const char *k, *v;
    size_t kn, vn;
    for (int i = 0; json_entry(json, n, i, &k, &kn, &v, &vn); i++) {
        const char *name = raw_text((Raw){k, kn});
        int f = name ? decl_find_field(&e->d->params, intern(name, strlen(name))) : -1;
        if (f >= 0 && e->d->params.v[f].te->type->kind != TY_CAP) continue;
        buf_printf(&e->error, "`%s` has no parameter `%s`", e->d->name, name ? name : "?");
        return;
    }
    Value r = call_function(in, e->d, e->args, NULL);
    json_encode(in, &e->result, r, e->d->te->type);
    decref(in, r);
}

static const char *start_journal(Call *c, Host *h, const char *path) {
    char hash[65];
    h->journal = os_create_private(path);
    if (!h->journal) return arena_printf("cannot create journal `%s`: %s", path, strerror(errno));
    program_hash(c->fp->p, hash);
    Buf b = {0};
    buf_printf(&b, "{\"journal\":1,\"factory\":\"%s\",\"program\":\"%s\",\"function\":", FACTORY_VERSION, hash);
    json_cstr(&b, c->function);
    buf_puts(&b, ",\"arguments\":");
    json_cstr(&b, c->arguments);
    buf_puts(&b, "}\n");
    bool ok = fwrite(b.p, 1, b.len, h->journal) == b.len;
    buf_free(&b);
    return ok ? NULL : "the journal could not be written";
}

static const char *open_journal(Call *c, Host *h, const char *path) {
    if (!read_file(path, &h->recorded)) return arena_printf("cannot read journal `%s`: %s", path, strerror(errno));
    index_journal(h);
    Raw v = {0};
    char hash[65];
    JournalLine *first = h->lines.n ? &h->lines.v[0] : NULL;
    if (!first || !json_member(first->text, first->len, "journal", &v.s, &v.n) || v.n != 1 || *v.s != '1')
        return "this is not a journal that this version can read";
    program_hash(c->fp->p, hash);
    if (!json_member(first->text, first->len, "program", &v.s, &v.n) || v.n != 66 || memcmp(v.s + 1, hash, 64) != 0)
        return "the journal was recorded with another program";
    const char *function = json_member(first->text, first->len, "function", &v.s, &v.n) ? raw_text(v) : NULL;
    const char *arguments = json_member(first->text, first->len, "arguments", &v.s, &v.n) ? raw_text(v) : NULL;
    if (!function || !arguments || strcmp(function, c->function) != 0 || strcmp(arguments, c->arguments) != 0)
        return "the journal was recorded with another function or other arguments";
    h->replaying = true;
    return NULL;
}

static void run_call(void *arg) {
    Call *c = arg;
    heap_use(c->heap);
    Program *p = c->fp->p;
    Host h;
    Interp in;
    Cancel limit = {0};
    const char *record = NULL, *replay = NULL, *bad = NULL;
    host_init(&h);
    h.capture = h.has_input = true;
    interp_init(&in, p, &h);
    if (c->callback) {
        h.granted[CAP_HOST] = true;
        h.ask = ask_host;
        h.ask_ctx = c;
    }
    Decl *d = p ? find_symbol(p->root, c->function) : NULL;
    size_t n = strlen(c->arguments);
    if (!p) refuse(c, "bad_program", "the program has errors; see factory_diagnostics");
    else if (!d || d->kind != D_FN || d->foreign) refuse(c, "no_function", arena_printf("the program has no function `%s`", c->function));
    else if (d->tparams.n || d->params.n > 16) refuse(c, "no_function", arena_printf("`%s` cannot be called from outside", c->function));
    else if ((bad = json_unsupported(d->te->type))) refuse(c, "no_function", arena_printf("the result of `%s` has no JSON form: %s", c->function, bad));
    else if (!json_valid(c->arguments, n) || c->arguments[strspn(c->arguments, " \t\r\n")] != '{') refuse(c, "bad_arguments", "the arguments are not a JSON object");
    else if ((bad = read_options(c, &h, &in, &limit, &record, &replay))) refuse(c, "bad_options", bad);
    else if (record && replay) refuse(c, "bad_options", "a call is recorded or replayed, not both");
    else if ((record && (bad = start_journal(c, &h, record))) || (replay && (bad = open_journal(c, &h, replay)))) refuse(c, "bad_journal", bad);
    else {
        Buf missing = {0};
        for (int i = 0; i < d->params.n; i++) {
            Type *t = d->params.v[i].te->type;
            if (t->kind == TY_CAP && replay) h.granted[t->cap] = true; /* nothing is touched */
            if (t->kind == TY_CAP && !h.granted[t->cap]) buf_printf(&missing, "%s%s", missing.len ? ", " : "", cap_names[t->cap]);
            if (t->kind != TY_CAP && (bad = json_unsupported(t))) break;
        }
        Entry e = {.c = c, .d = d};
        if (bad) {
            refuse(c, "no_function", arena_printf("a parameter of `%s` has no JSON form: %s", c->function, bad));
        } else if (missing.len) {
            refuse(c, "not_granted", arena_printf("`%s` asks for authority that was not granted: %s", c->function, buf_str(&missing)));
        } else {
            bool ok = interp_protect(&in, enter, &e);
            if (h.journal) {
                fprintf(h.journal, ok ? "{\"end\":\"exit\"}\n" : "{\"end\":\"fault\",\"fault\":\"%s\"}\n", in.fault.kind);
                fflush(h.journal);
            }
            if (e.error.len) {
                refuse(c, "bad_arguments", buf_str(&e.error));
            } else {
                Buf *b = &c->answer;
                buf_printf(b, "{\"ok\":%s", ok ? "true,\"result\":" : "false,\"fault\":");
                if (ok) buf_putn(b, buf_str(&e.result), e.result.len);
                else fault_json(b, &in.fault);
                buf_puts(b, ",\"stdout\":");
                json_str(b, buf_str(&h.out), h.out.len);
                buf_puts(b, ",\"stderr\":");
                json_str(b, buf_str(&h.err), h.err.len);
                buf_printf(b, ",\"effects\":%llu,\"steps\":%llu}", (unsigned long long)atomic_load(&h.effects), (unsigned long long)in.steps);
            }
        }
        buf_free(&missing);
        buf_free(&e.error);
        buf_free(&e.result);
    }
    interp_free(&in);
    host_free(&h);
    pthread_mutex_lock(&c->lock);
    c->finished = true;
    pthread_cond_broadcast(&c->changed);
    pthread_mutex_unlock(&c->lock);
}

char *factory_call(factory_program *fp, const char *function, const char *arguments, const char *options) {
    return factory_call_with(fp, function, arguments, options, fp->callback, fp->context);
}

char *factory_call_with(factory_program *fp, const char *function, const char *arguments, const char *options,
                        factory_callback callback, void *context) {
    Call c = {.fp = fp, .callback = callback, .context = context, .function = function ? function : "", .arguments = arguments ? arguments : "{}", .options = options};
    c.heap = heap_new(fp->heap);
    pthread_mutex_init(&c.lock, NULL);
    pthread_cond_init(&c.changed, NULL);
    Deep d = {.fn = run_call, .arg = &c};
    pthread_t t;
    if (!start_deep(&d, &t)) {
        refuse(&c, "no_thread", "cannot start a thread");
    } else {
        pthread_mutex_lock(&c.lock);
        while (!c.finished) {
            if (!c.asking || c.answered) {
                pthread_cond_wait(&c.changed, &c.lock);
                continue;
            }
            /* Not under the lock: the callback may take its time, or call Factory again. */
            factory_reply r = {0};
            const char *f = c.ask_function, *a = c.ask_arguments;
            pthread_mutex_unlock(&c.lock);
            callback(context, f, a, &r);
            if (!r.answered) factory_reply_error(&r, "the host gave no answer");
            pthread_mutex_lock(&c.lock);
            c.reply = r;
            c.answered = true;
            pthread_cond_broadcast(&c.changed);
        }
        pthread_mutex_unlock(&c.lock);
        pthread_join(t, NULL);
    }
    pthread_mutex_destroy(&c.lock);
    pthread_cond_destroy(&c.changed);
    heap_free(c.heap);
    return copy_text(&c.answer);
}
