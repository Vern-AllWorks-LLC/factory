/* Factory: capabilities, effects, and the effect journal.
 *
 * Every effect passes through host_effect. Recording appends the declared
 * operation, its arguments and its result as one JSON line. Replaying runs the
 * program again from the start and answers each operation from the journal
 * without touching the outside world.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include "host.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "foreign.h"
#include "json.h"
#include "maps.h"
#include "net.h"

#define MAX_IO ((size_t)64 << 20)

void host_init(Host *h) {
    memset(h, 0, sizeof *h);
    h->granted[CAP_CONSOLE] = true;
    pthread_mutex_init(&h->lock, NULL);
    atomic_init(&h->effects, 0);
}

void host_free(Host *h) {
    os_close_folder(h->read_folder);
    os_close_folder(h->write_folder);
    if (h->journal) fclose(h->journal);
    free(h->env_names.v);
    free(h->programs.v);
    free(h->hosts.v);
    buf_free(&h->out);
    buf_free(&h->err);
    buf_free(&h->recorded);
    free(h->lines.v);
    pthread_mutex_destroy(&h->lock);
}

uint64_t next_random(uint64_t *state) {
    uint64_t z = (*state += 0x9e3779b97f4a7c15u);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9u;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebu;
    return z ^ (z >> 31);
}

/* The outcome of an effect: a value, or a fault that ends the run. */
typedef struct {
    Value v;
    const char *kind, *message;
} Effect;

static Effect done(Value v) { return (Effect){v, NULL, NULL}; }
static Effect fault(const char *kind, const char *msg) { return (Effect){v_unit(), kind, msg}; }
static Effect failure(Interp *in, const char *what, const char *path) {
    return done(v_err(in, arena_printf("%s: %s", path, what)));
}

/* ---- files ---- */

/* Join the capability's folder and the path; NULL if the path tries to leave. */
static const char *beneath(Obj *cap, Obj *path, bool allow_dot) {
    if (memchr(path->u.s, 0, (size_t)path->n)) return NULL;
#ifdef _WIN32
    /* Drives, streams and the other separator lead elsewhere too. */
    if (strpbrk(path->u.s, ":\\")) return NULL;
#endif
    if (allow_dot && strcmp(path->u.s, ".") == 0) return cap->n ? cap->u.s : ".";
    for (const char *p = path->u.s;;) {
        size_t n = strcspn(p, "/");
        if (n == 0 || (n == 1 && p[0] == '.') || (n == 2 && p[0] == '.' && p[1] == '.')) return NULL;
        if (!p[n]) break;
        p += n + 1;
    }
    return cap->n ? arena_printf("%s/%s", cap->u.s, path->u.s) : path->u.s;
}

static Effect file_read(Interp *in, Folder *root, const char *rel, bool binary) {
    Buf b = {0};
    const char *err = os_read_beneath(root, rel, MAX_IO, &b);
    Effect r;
    if (err) r = failure(in, err, rel);
    else if (b.len > MAX_IO) r = failure(in, "the file is larger than 64 MB", rel);
    else if (binary) r = done(v_ok(in, new_bytes(in, buf_str(&b), b.len)));
    else if (utf8_count(buf_str(&b), b.len) < 0) r = failure(in, "the file is not valid UTF-8; see file.read_bytes", rel);
    else r = done(v_ok(in, new_text(in, buf_str(&b), b.len)));
    buf_free(&b);
    return r;
}

static int by_name(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static Effect file_list(Interp *in, Folder *root, const char *rel) {
    Names names = {0};
    const char *err = os_list_beneath(root, rel, &names);
    for (int i = 0; i < names.n && !err; i++)
        if (utf8_count(names.v[i], strlen(names.v[i])) < 0) err = "a name in the folder is not valid UTF-8";
    Effect r;
    if (err) {
        r = failure(in, err, rel);
    } else {
        if (names.n > 1) qsort(names.v, (size_t)names.n, sizeof *names.v, by_name);
        Value l = new_list(in, 0);
        for (int i = 0; i < names.n; i++) list_push(in, l.u.o, new_text(in, names.v[i], strlen(names.v[i])));
        r = done(v_ok(in, l));
    }
    free(names.v);
    return r;
}

static Effect file_done(Interp *in, const char *err, const char *rel) {
    return err ? failure(in, err, rel) : done(v_ok(in, v_unit()));
}

/* ---- processes ---- */

/* A child sees what every program needs, and granted variables. */
static char **child_env(Host *h) {
    VEC(char *) env = {0};
    for (int i = 0; i < os_basic_env_count + h->env_names.n; i++) {
        const char *name = i < os_basic_env_count ? os_basic_env[i] : h->env_names.v[i - os_basic_env_count], *val = getenv(name);
        if (val) vec_push(env, arena_printf("%s=%s", name, val));
    }
    vec_push(env, NULL);
    return env.v;
}

static bool stop_waiting(void *in) { return interp_cancelled(in); }

static Effect process_run(Interp *in, Host *h, Obj *cmd, Obj *input, int64_t timeout) {
    if (cmd->n == 0) return fault("invalid_argument", "process.run needs a command that is not empty");
    if (timeout <= 0) return fault("invalid_argument", "process.run needs a timeout above zero");
    char **argv = arena(((size_t)cmd->n + 1) * sizeof *argv);
    for (int64_t i = 0; i < cmd->n; i++) {
        Obj *t = cmd->u.v[i].u.o;
        if (memchr(t->u.s, 0, (size_t)t->n))
            return fault("invalid_argument", "a command argument contains U+0000");
        argv[i] = t->u.s;
    }
    bool allowed = false;
    for (int i = 0; i < h->programs.n; i++) allowed |= strcmp(h->programs.v[i], argv[0]) == 0;
    if (!allowed)
        return fault("permission_denied", arena_printf("program `%s` was not granted; allow it with --allow-run=%s",
                                                       argv[0], argv[0]));
    fflush(stdout);
    char **env = child_env(h);
    OsCommand c = {.argv = argv, .env = env, .input = input->u.s, .input_len = (size_t)input->n, .timeout_ms = timeout,
                   .max_output = MAX_IO, .cancelled = stop_waiting, .ctx = in};
    OsResult o = {0};
    const char *err = os_run(&c, &o);
    free(env);
    if (!err && (utf8_count(buf_str(&o.out), o.out.len) < 0 || utf8_count(buf_str(&o.err), o.err.len) < 0))
        err = "the output is not valid UTF-8";
    Effect r;
    if (err) {
        r = failure(in, err, argv[0]);
    } else {
        Value v = new_agg(in, 0, 3), out = new_text(in, buf_str(&o.out), o.out.len), e = new_text(in, buf_str(&o.err), o.err.len);
        v.u.o->u.v[0] = v_int(o.status);
        v.u.o->u.v[1] = out;
        v.u.o->u.v[2] = e;
        r = done(v_ok(in, v));
    }
    buf_free(&o.out);
    buf_free(&o.err);
    return r;
}

/* ---- HTTP ---- */

/* Text that C code will read as a string must not contain U+0000. */
static bool plain(Obj *t) { return !memchr(t->u.s, 0, (size_t)t->n); }

/* Read and authorise a request. On success r->kind is NULL. The call points
 * into the request, which must outlive it. */
static HttpCall read_request(Interp *in, Host *h, Value request, const char **host, Effect *r) {
    enum { METHOD, URL, HEADERS, BODY, TIMEOUT }; /* fields of HttpRequest */
    Obj *headers = variant_field(request, HEADERS).u.o, *body = variant_field(request, BODY).u.o;
    Obj *method = variant_field(request, METHOD).u.o, *url = variant_field(request, URL).u.o;
    HttpCall c = {.method = method->u.s, .url = url->u.s, .nheaders = (int)headers->n, .body = body->u.s,
                  .body_len = (size_t)body->n, .timeout_ms = variant_field(request, TIMEOUT).u.i,
                  .cancelled = stop_waiting, .ctx = in};
    bool ok = plain(method) && plain(url);
    c.headers = arena(((size_t)headers->n + 1) * sizeof *c.headers);
    MapPlace at = {0, 0};
    for (int i = 0; i < c.nheaders; i++) {
        Value *e = map_next(headers, &at);
        Obj *k = e[0].u.o, *v = e[1].u.o;
        ok &= plain(k) && plain(v);
        c.headers[i] = (Header){k->u.s, v->u.s};
    }
    *host = "";
    *r = done(v_unit());
    if (!ok) return *r = fault("invalid_argument", "the request contains U+0000"), c;
    Buf name = {0};
    const char *bad = url_host(c.url, &name);
    *host = arena_printf("%s", buf_str(&name));
    buf_free(&name);
    if (!bad) bad = http_invalid(&c);
    if (bad) return *r = fault("invalid_argument", bad), c;
    bool allowed = false;
    for (int i = 0; i < h->hosts.n; i++) allowed |= strcmp(h->hosts.v[i], *host) == 0;
    if (!allowed)
        *r = fault("permission_denied",
                   arena_printf("host `%s` was not granted; allow it with --allow-net=%s", *host, *host));
    fflush(stdout);
    return c;
}

static Value header_map(Interp *in, HttpReply *reply) {
    Value map = new_map(in);
    for (int i = 0; i < reply->headers.n; i++) {
        Value k = new_text(in, reply->headers.v[i].name, strlen(reply->headers.v[i].name));
        Value v = new_text(in, reply->headers.v[i].value, strlen(reply->headers.v[i].value));
        map_put(in, map.u.o, k, v);
    }
    return map;
}

static int64_t read_upload(void *file, char *out, size_t n) { return os_read_file(file, out, n); }

/* With an upload, the body is that file, of any size, and is never held in memory. */
static Effect net_request(Interp *in, Host *h, Value request, const char *upload) {
    const char *host;
    Effect r;
    OsFile *file = NULL;
    HttpCall c = read_request(in, h, request, &host, &r);
    if (r.kind) return r;
    if (upload) {
        if (!h->granted[CAP_FILE_READ]) return fault("permission_denied", "FileRead was not granted");
        if (c.body_len) return fault("invalid_argument", "net.upload sends the file, so the body of the request must be empty");
        const char *bad = os_open_beneath(h->read_folder, upload, &file, &c.upload_size);
        if (bad) return failure(in, bad, upload);
        c.read = read_upload;
        c.read_ctx = file;
    }
    HttpReply reply = {0};
    const char *err = http_send(&c, &reply);
    if (file) os_close_file(file);
    if (err) {
        r = failure(in, err, host);
    } else {
        Value map = header_map(in, &reply), body = new_bytes(in, buf_str(&reply.body), reply.body.len);
        Value v = new_agg(in, 0, 3);
        v.u.o->u.v[0] = v_int(reply.status);
        v.u.o->u.v[1] = map;
        v.u.o->u.v[2] = body;
        r = done(v_ok(in, v));
    }
    buf_free(&reply.body);
    free(reply.headers.v);
    return r;
}

/* ---- the remaining effects ---- */

static Effect print_line(Interp *in, Host *h, bool err, Obj *t) {
    if (h->capture || in->buffered) {
        Buf *b = in->buffered ? (err ? &in->err : &in->out) : (err ? &h->err : &h->out);
        if (b->len + (size_t)t->n > MAX_IO) return fault("output_limit", "the console output is larger than 64 MB");
        buf_putn(b, t->u.s, (size_t)t->n);
        buf_putc(b, '\n');
    } else {
        FILE *f = err ? stderr : stdout;
        fwrite(t->u.s, 1, (size_t)t->n, f);
        fputc('\n', f);
    }
    return done(v_unit());
}

/* Standard input is read by a thread of its own, one line when one is asked for,
 * so that whoever waits for it can stop waiting. A line that arrives too late
 * for one reader is there for the next. */
static struct {
    pthread_mutex_t lock;
    pthread_cond_t changed;
    bool started, wanted, ready, over;
    Buf line;
} keyboard = {.lock = PTHREAD_MUTEX_INITIALIZER, .changed = PTHREAD_COND_INITIALIZER};

static void *read_keyboard(void *arg) {
    static char buf[65536];
    int at = 0, n = 0;
    (void)arg;
    pthread_mutex_lock(&keyboard.lock);
    for (;;) {
        while (!keyboard.wanted) pthread_cond_wait(&keyboard.changed, &keyboard.lock);
        pthread_mutex_unlock(&keyboard.lock);
        Buf line = {0};
        bool end = false, eof = false;
        while (!end && !eof && line.len <= MAX_IO) {
            if (at == n) n = os_read_input(buf, sizeof buf), at = 0;
            if (n <= 0) {
                n = 0;
                eof = true;
                break;
            }
            char *nl = memchr(buf + at, '\n', (size_t)(n - at));
            int to = nl ? (int)(nl - buf) : n;
            buf_putn(&line, buf + at, (size_t)(to - at));
            end = nl != NULL;
            at = to + end;
        }
        pthread_mutex_lock(&keyboard.lock);
        buf_free(&keyboard.line);
        keyboard.line = line;
        keyboard.ready = end || line.len > 0;
        keyboard.over = eof && !keyboard.ready;
        keyboard.wanted = false;
        pthread_cond_broadcast(&keyboard.changed);
        if (keyboard.over) break;
    }
    pthread_mutex_unlock(&keyboard.lock);
    return NULL;
}

/* Wait for a line. Returns false at the end of input, or when the task must stop. */
static bool next_line(Interp *in, Buf *out) {
    pthread_mutex_lock(&keyboard.lock);
    if (!keyboard.started) {
        pthread_t t;
        keyboard.started = true;
        keyboard.over = pthread_create(&t, NULL, read_keyboard, NULL) != 0;
        if (!keyboard.over) pthread_detach(t);
    }
    while (!keyboard.ready && !keyboard.over && !interp_cancelled(in)) {
        struct timespec until;
        int64_t ms = os_now_ms() + 50;
        until.tv_sec = (time_t)(ms / 1000);
        until.tv_nsec = (long)(ms % 1000) * 1000000;
        if (!keyboard.wanted) {
            keyboard.wanted = true;
            pthread_cond_broadcast(&keyboard.changed);
        }
        pthread_cond_timedwait(&keyboard.changed, &keyboard.lock, &until);
    }
    bool got = keyboard.ready && !interp_cancelled(in);
    if (got) {
        *out = keyboard.line;
        memset(&keyboard.line, 0, sizeof keyboard.line);
        keyboard.ready = false;
    }
    pthread_mutex_unlock(&keyboard.lock);
    return got;
}

static bool next_given_line(Host *h, Buf *out) {
    pthread_mutex_lock(&h->lock);
    bool got = h->input_len > 0;
    if (got) {
        const char *nl = memchr(h->input, '\n', h->input_len);
        size_t n = nl ? (size_t)(nl - h->input) : h->input_len;
        buf_putn(out, h->input, n);
        n += nl != NULL;
        h->input += n;
        h->input_len -= n;
    }
    pthread_mutex_unlock(&h->lock);
    return got;
}

static Effect read_line(Interp *in, Host *h) {
    Buf b = {0};
    fflush(stdout);
    if (!(h->has_input ? next_given_line(h, &b) : next_line(in, &b))) return buf_free(&b), done(v_tag(0));
    if (b.len && b.p[b.len - 1] == '\r') b.p[--b.len] = 0;
    Effect r;
    if (b.len > MAX_IO) r = fault("invalid_input", "a line of standard input is larger than 64 MB");
    else if (utf8_count(buf_str(&b), b.len) < 0) r = fault("invalid_input", "standard input is not valid UTF-8");
    else r = done(v_some(in, new_text(in, buf_str(&b), b.len)));
    buf_free(&b);
    return r;
}

static Effect random_int(Interp *in, Host *h, int64_t from, int64_t to) {
    if (from >= to) return fault("invalid_argument", "random.int needs from < to");
    if (!in->rng_ready && h->seeded) {
        /* Each task draws from its own stream, so scheduling cannot change a seeded run. */
        char hex[65];
        sha256_hex(in->task, strlen(in->task), hex);
        hex[16] = 0;
        in->rng = h->seed ^ (*in->task ? strtoull(hex, NULL, 16) : 0);
        in->rng_ready = true;
    }
    uint64_t span = (uint64_t)to - (uint64_t)from, r;
    uint64_t limit = UINT64_MAX - UINT64_MAX % span;
    do {
        if (in->rng_ready) {
            r = next_random(&in->rng);
            continue;
        }
        if (in->pool_left == 0) {
            if (!os_random(in->pool, sizeof in->pool)) return fault("invalid_input", "no source of randomness");
            in->pool_left = (int)(sizeof in->pool / sizeof *in->pool);
        }
        r = in->pool[--in->pool_left];
        in->pool[in->pool_left] = 0; /* what was given out is not kept */
    } while (r >= limit);
    return done(v_int((int64_t)((uint64_t)from + r % span)));
}

static Effect perform(Interp *in, Host *h, const Builtin *b, Value *a) {
    int cap = b->params[0]->cap;
    if (!h->granted[cap])
        return fault("permission_denied", arena_printf("%s was not granted", cap_names[cap]));
    const char *rel = NULL;
    Folder *root = cap == CAP_FILE_READ ? h->read_folder : h->write_folder;
    bool upload = b->id == B_NET_UPLOAD;
    if (cap == CAP_FILE_READ || cap == CAP_FILE_WRITE || upload) {
        rel = beneath(a[upload ? 1 : 0].u.o, a[upload ? 3 : 1].u.o, b->id == B_FILE_LIST);
        if (!rel)
            return fault("permission_denied",
                         "a path must be relative to the granted folder, without `.` or `..` parts");
    }
    switch (b->id) {
    case B_CONSOLE_PRINT: return print_line(in, h, false, a[1].u.o);
    case B_CONSOLE_ERROR: return print_line(in, h, true, a[1].u.o);
    case B_CONSOLE_READ_LINE: return read_line(in, h);
    case B_FILE_READ: return file_read(in, root, rel, false);
    case B_FILE_READ_BYTES: return file_read(in, root, rel, true);
    case B_FILE_LIST: return file_list(in, root, rel);
    case B_FILE_WRITE: case B_FILE_WRITE_BYTES: case B_FILE_APPEND:
        return file_done(in, os_write_beneath(root, rel, a[2].u.o->u.s, (size_t)a[2].u.o->n, b->id == B_FILE_APPEND), rel);
    case B_FILE_REMOVE: return file_done(in, os_remove_beneath(root, rel), rel);
    case B_ENV_GET: {
        const char *name = a[1].u.o->u.s;
        bool allowed = false;
        for (int i = 0; i < h->env_names.n; i++) allowed |= strcmp(h->env_names.v[i], name) == 0;
        if (!allowed)
            return fault("permission_denied",
                         arena_printf("variable `%s` was not granted; allow it with --allow-env=%s", name, name));
        const char *val = getenv(name);
        if (!val) return done(v_tag(0));
        if (utf8_count(val, strlen(val)) < 0) return fault("invalid_input", "the variable is not valid UTF-8");
        return done(v_some(in, new_text(in, val, strlen(val))));
    }
    case B_CLOCK_NOW_MS: return done(v_int(os_now_ms()));
    case B_CLOCK_SLEEP_MS: {
        int64_t ms = a[1].u.i;
        if (ms < 0) return fault("invalid_argument", "clock.sleep_ms needs a duration that is not negative");
        fflush(stdout);
        /* In short naps, so that a cancelled task ends soon. */
        int64_t end = os_monotonic_ms(), left;
        if (!add_i64(end, ms, &end)) end = INT64_MAX;
        while ((left = end - os_monotonic_ms()) > 0 && !interp_cancelled(in)) {
            if (left > 50) left = 50;
            os_sleep_ms((int)left);
        }
        return done(v_unit());
    }
    case B_RANDOM_INT: return random_int(in, h, a[1].u.i, a[2].u.i);
    case B_NET_REQUEST: return net_request(in, h, a[1], NULL);
    case B_NET_UPLOAD: return net_request(in, h, a[2], rel);
    case B_PROCESS_RUN: return process_run(in, h, a[1].u.o, a[2].u.o, a[3].u.i);
    default: return fault("internal", "unknown effect");
    }
}

/* ---- journal ---- */

void index_journal(Host *h) {
    size_t pos = 0;
    while (pos < h->recorded.len) {
        const char *p = h->recorded.p + pos, *end = memchr(p, '\n', h->recorded.len - pos), *v;
        JournalLine l = {.text = p, .task = "", .len = end ? (size_t)(end - p) : h->recorded.len - pos};
        size_t vn;
        if (json_member(p, l.len, "task", &v, &vn) && vn >= 2) l.task = v + 1, l.task_len = vn - 2;
        vec_push(h->lines, l);
        pos += l.len + 1;
    }
}

/* The next effect that this task recorded. */
static bool next_recorded(Interp *in, Host *h, const char **line, size_t *n) {
    size_t len = strlen(in->task);
    for (int i = in->journal_pos ? in->journal_pos : 1; i < h->lines.n; i++) {
        JournalLine *l = &h->lines.v[i];
        if (l->task_len != len || memcmp(l->task, in->task, len) != 0) continue;
        in->journal_pos = i + 1;
        *line = l->text;
        *n = l->len;
        return true;
    }
    return false;
}

void pass_output(Interp *to, Interp *from) {
    Host *h = to->host;
    Buf *src[] = {&from->out, &from->err};
    for (int i = 0; i < 2; i++) {
        if (!src[i]->len) continue;
        if (to->buffered) buf_putn(i ? &to->err : &to->out, src[i]->p, src[i]->len);
        else if (h->capture) buf_putn(i ? &h->err : &h->out, src[i]->p, src[i]->len);
        else fwrite(src[i]->p, 1, src[i]->len, i ? stderr : stdout);
        src[i]->len = 0;
    }
}

static void encode_args(Interp *in, Buf *b, Expr *e, Value *a) {
    buf_putc(b, '[');
    for (int i = 0; i < e->nargs; i++) {
        if (i) buf_putc(b, ',');
        /* A capability is identified by the folder it was narrowed to. */
        if (a[i].k == V_OBJ && a[i].u.o->kind == O_CAP) json_cstr(b, a[i].u.o->u.s);
        else json_encode(in, b, a[i], e->args[i]->type);
    }
    buf_putc(b, ']');
}

static Effect replay(Interp *in, Host *h, const char *op, Buf *args, Type *result) {
    const char *line, *v;
    size_t n, vn;
#define DIVERGED(...) return fault("replay_diverged", arena_printf(__VA_ARGS__))
    unsigned long long seq = (unsigned long long)in->seq;
    if (!next_recorded(in, h, &line, &n) || !json_member(line, n, "op", &v, &vn))
        DIVERGED("effect %llu is %s, but the journal has no more effects", seq, op);
    if (vn != strlen(op) + 2 || memcmp(v + 1, op, vn - 2) != 0)
        DIVERGED("effect %llu is %s, but the journal has %.*s", seq, op, (int)vn, v);
    if (!json_member(line, n, "arguments", &v, &vn) || vn != args->len || memcmp(v, args->p, vn) != 0)
        DIVERGED("effect %llu calls %s with other arguments: %.200s, but the journal has %.*s", seq, op,
                 buf_str(args), (int)(vn > 200 ? 200 : vn), v);
    if (json_member(line, n, "fault", &v, &vn)) {
        const char *k, *m;
        size_t kn, mn;
        if (!json_member(v, vn, "kind", &k, &kn) || !json_member(v, vn, "message", &m, &mn) || kn < 2)
            DIVERGED("effect %llu is damaged in the journal", seq);
        Value msg = v_unit();
        Buf err = {0};
        bool ok = json_decode(in, m, mn, type_make(TY_TEXT, NULL, NULL, NULL, 0, NULL), &msg, &err);
        buf_free(&err);
        return fault(intern(k + 1, kn - 2), ok ? arena_printf("%s", msg.u.o->u.s) : "damaged");
    }
    Value r = v_unit();
    Buf err = {0};
    bool ok = json_member(line, n, "result", &v, &vn) && json_decode(in, v, vn, result, &r, &err);
    const char *why = arena_printf("%s", err.len ? err.p : "no result");
    buf_free(&err);
    if (!ok) DIVERGED("the result of effect %llu is damaged in the journal: %s", seq, why);
#undef DIVERGED
    return done(r);
}

/* Append one effect to the journal. Returns an error message or NULL. */
static const char *record(Interp *in, Host *h, const char *op, Buf *args, Type *result, Effect *r) {
    Buf line = {0};
    buf_printf(&line, "{\"seq\":%llu,", (unsigned long long)in->seq);
    if (*in->task) buf_printf(&line, "\"task\":\"%s\",", in->task);
    buf_printf(&line, "\"op\":\"%s\",\"arguments\":%s,", op, buf_str(args));
    if (r->kind) {
        buf_printf(&line, "\"fault\":{\"kind\":\"%s\",\"message\":", r->kind);
        json_cstr(&line, r->message);
        buf_putc(&line, '}');
    } else {
        buf_puts(&line, "\"result\":");
        json_encode(in, &line, r->v, result);
    }
    buf_puts(&line, "}\n");
    pthread_mutex_lock(&h->lock);
    bool ok = fwrite(line.p, 1, line.len, h->journal) == line.len && fflush(h->journal) == 0;
    pthread_mutex_unlock(&h->lock);
    buf_free(&line);
    return ok ? NULL : "the journal could not be written";
}

/* Number an effect, then perform, record or replay it. Consumes args. */
static Value journaled(Interp *in, const char *op, Buf *args, Type *result, Effect (*act)(Interp *, Host *, void *),
                       void *ctx) {
    Host *h = in->host;
    in->seq++;
    atomic_fetch_add(&h->effects, 1);
    Effect r = h->replaying ? replay(in, h, op, args, result) : act(in, h, ctx);
    if (h->journal) {
        const char *bad = record(in, h, op, args, result, &r);
        if (bad) r = fault("journal_failed", bad);
    }
    buf_free(args);
    if (r.kind) raise_fault(in, r.kind, NULL, 0, 0, "%s", r.message);
    /* The effect may have been cut short, so nothing may be built on its result. */
    if (in->cancel && interp_cancelled(in)) raise_cancelled(in);
    return r.v;
}

typedef struct {
    const Builtin *b;
    Value *a;
} Plain;

static Effect perform_plain(Interp *in, Host *h, void *ctx) {
    Plain *p = ctx;
    return perform(in, h, p->b, p->a);
}

Value host_effect(Interp *in, Expr *e, Value *a) {
    Host *h = in->host;
    const Builtin *b = e->builtin;
    if (!h) raise_fault(in, "internal", NULL, 0, 0, "effects are not available here");
    char op[64];
    snprintf(op, sizeof op, "%s.%s", b->ns, b->name);
    Buf args = {0};
    /* Encoding the arguments is only worth it for a journal. */
    if (h->journal || h->replaying) encode_args(in, &args, e, a);
    Plain p = {b, a};
    Value r = journaled(in, op, &args, b->result, perform_plain, &p);
    if (h->replaying && b->id == B_CONSOLE_PRINT) print_line(in, h, false, a[1].u.o);
    if (h->replaying && b->id == B_CONSOLE_ERROR) print_line(in, h, true, a[1].u.o);
    return r;
}

/* ---- streams ---- */

struct Stream {
    Stream *next;
    Expr *e;
    Value args[2]; /* keeps the request alive while it is sent */
    HttpStream *http;
    bool begun, over;
};

Stream *stream_open(Interp *in, Expr *e, Value *args) {
    if (!in->host) raise_fault(in, "internal", NULL, 0, 0, "effects are not available here");
    Stream *s = xmalloc(sizeof *s);
    *s = (Stream){.next = in->streams, .e = e, .args = {args[0], args[1]}};
    return in->streams = s;
}

/* After a fault the values are swept, so only the connection is left to close. */
void stream_abandon(Interp *in) {
    Stream *s = in->streams;
    in->streams = s->next;
    if (s->http) http_close(s->http);
    free(s);
}

void stream_close(Interp *in, Stream *s) {
    Value a = s->args[0], b = s->args[1];
    stream_abandon(in);
    decref(in, a);
    decref(in, b);
}

enum { EVENT_STARTED, EVENT_DATA, EVENT_FINISHED, EVENT_FAILED }; /* variants of HttpEvent */

static Effect event1(Interp *in, int tag, Value v) {
    Value e = new_agg(in, tag, 1);
    e.u.o->u.v[0] = v;
    return done(e);
}

static Effect next_event(Interp *in, Host *h, void *ctx) {
    Stream *s = ctx;
    const char *err = NULL;
    if (!s->begun) {
        const char *host;
        Effect r;
        if (!h->granted[CAP_NET]) return fault("permission_denied", "Net was not granted");
        HttpCall c = read_request(in, h, s->args[1], &host, &r);
        if (r.kind) return r;
        s->http = http_open(&c, &err);
    }
    HttpReply reply = {0};
    HttpStep step = err ? HTTP_FAILED : http_next(s->http, &reply, &err);
    Effect r;
    switch (step) {
    case HTTP_STARTED: {
        Value map = header_map(in, &reply), v = new_agg(in, EVENT_STARTED, 2);
        v.u.o->u.v[0] = v_int(reply.status);
        v.u.o->u.v[1] = map;
        r = done(v);
        break;
    }
    case HTTP_DATA: r = event1(in, EVENT_DATA, new_bytes(in, reply.body.p, reply.body.len)); break;
    case HTTP_FINISHED: r = done(v_tag(EVENT_FINISHED)); break;
    default: r = event1(in, EVENT_FAILED, new_text(in, err, strlen(err)));
    }
    buf_free(&reply.body);
    free(reply.headers.v);
    return r;
}

bool stream_next(Interp *in, Stream *s, Value *event) {
    if (s->over) return false;
    Buf args = {0};
    if (in->host->journal || in->host->replaying) {
        /* The first event carries the request, and the others only follow it. */
        if (s->begun) buf_puts(&args, "[]");
        else encode_args(in, &args, s->e, s->args);
    }
    *event = journaled(in, "net.stream", &args, s->e->type->a, next_event, s);
    s->begun = true;
    int tag = value_tag(*event);
    s->over = tag == EVENT_FINISHED || tag == EVENT_FAILED;
    return true;
}

Value collect_stream(Interp *in, Expr *e, Value *args) {
    Value list = new_list(in, 0), a[2] = {incref(args[0]), incref(args[1])}, event;
    Stream *s = stream_open(in, e, a);
    while (stream_next(in, s, &event)) list_push(in, list.u.o, event);
    stream_close(in, s);
    return list;
}

/* ---- deadlines ---- */

static Type *late_type(void) {
    return type_make(TY_LIST, type_make(TY_BOOL, NULL, NULL, NULL, 0, NULL), NULL, NULL, 0, NULL);
}

static void late_args(Buf *b, int64_t within, int64_t n) {
    buf_printf(b, "[%lld,%lld]", (long long)within, (long long)n);
}

const char *record_late(Interp *in, int64_t within, int64_t n, const bool *late) {
    Host *h = in->host;
    in->seq++;
    atomic_fetch_add(&h->effects, 1);
    if (!h->journal) return NULL;
    Buf line = {0};
    /* Written by hand, because a fault may be pending and nothing may raise another. */
    buf_printf(&line, "{\"seq\":%llu,", (unsigned long long)in->seq);
    if (*in->task) buf_printf(&line, "\"task\":\"%s\",", in->task);
    buf_puts(&line, "\"op\":\"parallel.within\",\"arguments\":");
    late_args(&line, within, n);
    buf_puts(&line, ",\"result\":[");
    for (int64_t i = 0; i < n; i++) buf_printf(&line, "%s%s", i ? "," : "", late[i] ? "true" : "false");
    buf_puts(&line, "]}\n");
    pthread_mutex_lock(&h->lock);
    bool ok = fwrite(line.p, 1, line.len, h->journal) == line.len && fflush(h->journal) == 0;
    pthread_mutex_unlock(&h->lock);
    buf_free(&line);
    return ok ? NULL : "the journal could not be written";
}

bool recall_late(Interp *in, int64_t within, int64_t n, bool *late) {
    Host *h = in->host;
    if (!h->replaying) return false;
    in->seq++;
    atomic_fetch_add(&h->effects, 1);
    Buf args = {0};
    late_args(&args, within, n);
    Effect r = replay(in, h, "parallel.within", &args, late_type());
    buf_free(&args);
    if (!r.kind && r.v.u.o->n != n) r = fault("replay_diverged", "the journal has another number of tasks");
    if (r.kind) {
        free(late);
        raise_fault(in, r.kind, NULL, 0, 0, "%s", r.message);
    }
    for (int64_t i = 0; i < n; i++) {
        late[i] = list_item(r.v.u.o, i).u.i;
        if (!late[i]) continue;
        /* What a late task did before it was stopped is not replayed. */
        const char *task = arena_printf("%s%s%d.%lld", in->task, *in->task ? "/" : "", in->groups, (long long)i);
        size_t len = strlen(task);
        for (int j = 1; j < h->lines.n; j++) {
            JournalLine *l = &h->lines.v[j];
            if (l->task_len >= len && memcmp(l->task, task, len) == 0 && (l->task_len == len || l->task[len] == '/'))
                atomic_fetch_add(&h->effects, 1);
        }
    }
    decref(in, r.v);
    return true;
}

/* ---- functions of the host program ---- */

typedef struct {
    Decl *d;
    const char *arguments;
} Foreign;

static Effect perform_foreign(Interp *in, Host *h, void *ctx) {
    Foreign *f = ctx;
    Type *t = f->d->te->type->a;
    if (!h->ask) return fault("permission_denied", "Host was not granted; only a program that embeds Factory can grant it");
    Buf out = {0}, err = {0};
    Effect r;
    Value v;
    /* The host is not trusted to answer in the right form, or in UTF-8. */
    if (!h->ask(h->ask_ctx, f->d->name, f->arguments, &out)) {
        bool ok = utf8_count(buf_str(&out), out.len) >= 0;
        r = done(v_err(in, ok ? out.p : "the host gave a message that is not UTF-8"));
    } else if (json_decode(in, buf_str(&out), out.len, t, &v, &err)) {
        r = done(v_ok(in, v));
    } else {
        r = done(v_err(in, arena_printf("the host gave an answer of the wrong form: %s", buf_str(&err))));
    }
    buf_free(&out);
    buf_free(&err);
    return r;
}

Value call_foreign(Interp *in, Decl *d, Value *args) {
    if (!in->host) raise_fault(in, "internal", NULL, 0, 0, "effects are not available here");
    Buf b = {0};
    buf_putc(&b, '{');
    for (int i = 0; i < d->params.n; i++) {
        Param *p = &d->params.v[i];
        if (p->te->type->kind == TY_CAP) continue;
        if (b.len > 1) buf_putc(&b, ',');
        json_cstr(&b, p->name);
        buf_putc(&b, ':');
        json_encode(in, &b, args[i], p->te->type);
    }
    buf_putc(&b, '}');
    Foreign f = {d, arena_strn(buf_str(&b), b.len)};
    return journaled(in, arena_printf("foreign.%s", d->name), &b, d->te->type, perform_foreign, &f);
}
