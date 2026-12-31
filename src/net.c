/* Factory: HTTP requests.
 *
 * TLS belongs in a library that is maintained for it, so requests go through
 * libcurl. It is loaded when the first request is made: Factory builds and
 * runs without it, and only net.request then fails.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include "net.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "os.h"

#define MAX_REPLY ((size_t)64 << 20)

#ifndef _WIN32 /* net_win.c has the other half for Windows */

/* The parts of libcurl's stable binary interface that are used here. */
enum {
    OPT_WRITEDATA = 10001, OPT_URL = 10002, OPT_ERRORBUFFER = 10010, OPT_POSTFIELDS = 10015,
    OPT_READDATA = 10009, OPT_READFUNCTION = 20012, OPT_INFILESIZE_LARGE = 30115, OPT_UPLOAD = 46,
    OPT_HTTPHEADER = 10023, OPT_HEADERDATA = 10029, OPT_CUSTOMREQUEST = 10036, OPT_XFERINFODATA = 10057,
    OPT_WRITEFUNCTION = 20011, OPT_HEADERFUNCTION = 20079, OPT_XFERINFOFUNCTION = 20219,
    OPT_POSTFIELDSIZE_LARGE = 30120, OPT_NOPROGRESS = 43, OPT_NOBODY = 44, OPT_FOLLOWLOCATION = 52,
    OPT_NOSIGNAL = 99, OPT_TIMEOUT_MS = 155, OPT_PROTOCOLS = 181, OPT_PATH_AS_IS = 234,
    OPT_SUPPRESS_CONNECT_HEADERS = 265, INFO_RESPONSE_CODE = 0x200002, GLOBAL_DEFAULT = 3,
    PROTOCOL_HTTP = 1, PROTOCOL_HTTPS = 2, ERROR_SIZE = 256
};

static struct {
    int (*global_init)(long);
    void *(*easy_init)(void);
    int (*easy_setopt)(void *, int, ...);
    int (*easy_perform)(void *);
    int (*easy_getinfo)(void *, int, ...);
    void (*easy_cleanup)(void *);
    const char *(*easy_strerror)(int);
    char *(*version)(void);
    void *(*slist_append)(void *, const char *);
    void (*slist_free_all)(void *);
    void *(*multi_init)(void);
    int (*multi_add_handle)(void *, void *);
    int (*multi_remove_handle)(void *, void *);
    int (*multi_perform)(void *, int *);
    int (*multi_wait)(void *, void *, unsigned, int, int *);
    void *(*multi_info_read)(void *, int *);
    int (*multi_cleanup)(void *);
    bool ready;
} curl;

static pthread_once_t curl_once = PTHREAD_ONCE_INIT;

static void load_curl(void) {
    static const char *const names[] = {"libcurl.so.4", "libcurl.so", "libcurl.4.dylib", "libcurl.dylib"};
    void *lib = os_load_library(names, sizeof names / sizeof *names);
    if (!lib) return;
    bool ok = true;
    /* POSIX defines this conversion of an object pointer to a function pointer. */
#define LOAD(field, symbol) ok &= (*(void **)&curl.field = os_symbol(lib, symbol)) != NULL
    LOAD(global_init, "curl_global_init");
    LOAD(easy_init, "curl_easy_init");
    LOAD(easy_setopt, "curl_easy_setopt");
    LOAD(easy_perform, "curl_easy_perform");
    LOAD(easy_getinfo, "curl_easy_getinfo");
    LOAD(easy_cleanup, "curl_easy_cleanup");
    LOAD(easy_strerror, "curl_easy_strerror");
    LOAD(version, "curl_version");
    LOAD(slist_append, "curl_slist_append");
    LOAD(slist_free_all, "curl_slist_free_all");
    LOAD(multi_init, "curl_multi_init");
    LOAD(multi_add_handle, "curl_multi_add_handle");
    LOAD(multi_remove_handle, "curl_multi_remove_handle");
    LOAD(multi_perform, "curl_multi_perform");
    LOAD(multi_wait, "curl_multi_wait");
    LOAD(multi_info_read, "curl_multi_info_read");
    LOAD(multi_cleanup, "curl_multi_cleanup");
#undef LOAD
    curl.ready = ok && curl.global_init(GLOBAL_DEFAULT) == 0;
}

#endif

/* The accepted authorities are kept so plain that no other parser could read
 * a different host in them: letters, digits, dots, hyphens and a port. */
const char *url_host(const char *url, Buf *host) {
    bool tls = strncmp(url, "https://", 8) == 0;
    if (!tls && strncmp(url, "http://", 7) != 0) return "a URL starts with https:// or http://";
    for (const char *c = url; *c; c++)
        if ((unsigned char)*c <= ' ' || (unsigned char)*c >= 0x7f || *c == '\\')
            return "a URL has only printable ASCII, percent-encoded where needed";
    const char *p = url + (tls ? 8 : 7), *h = p;
    while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '.' || *p == '-') p++;
    if (p == h || p - h > 253 || *h == '.' || *h == '-') return "the URL has no valid host name";
    for (const char *c = h; c < p; c++) buf_putc(host, (char)(*c >= 'A' && *c <= 'Z' ? *c + 32 : *c));
    if (*p == ':') {
        long port = 0;
        const char *d = ++p;
        while (*p >= '0' && *p <= '9' && p - d < 5) port = port * 10 + (*p++ - '0');
        if (p == d || port < 1 || port > 65535) return "the URL has no valid port";
        if (port != (tls ? 443 : 80)) buf_printf(host, ":%ld", port);
    }
    if (*p && *p != '/' && *p != '?') return "the URL has something other than a path after the host";
    return NULL;
}

static bool token(const char *s) {
    if (!*s) return false;
    for (; *s; s++)
        if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || strchr("!#$%&'*+-.^_`|~", *s)))
            return false;
    return true;
}

static bool same_word(const char *a, const char *b) {
    for (; *a && *b; a++, b++)
        if ((*a | 32) != (*b | 32)) return false;
    return *a == *b;
}

const char *http_invalid(HttpCall *c) {
    /* These decide who gets the request and where it ends, so they are not up to the program. */
    static const char *const reserved[] = {"host", "content-length", "transfer-encoding", "connection", "upgrade", "te", "trailer"};
    if (!*c->method || strlen(c->method) > 16) return "the method must be a word such as GET";
    for (const char *m = c->method; *m; m++)
        if (*m < 'A' || *m > 'Z') return "the method must be a word in capitals, such as GET";
    if (strcmp(c->method, "CONNECT") == 0) return "the method CONNECT is not supported";
    if (c->timeout_ms <= 0) return "the timeout must be above zero";
    for (int i = 0; i < c->nheaders; i++) {
        if (!token(c->headers[i].name)) return "a header name is not valid";
        for (const char *v = c->headers[i].value; *v; v++)
            if ((unsigned char)*v < ' ' || *v == 0x7f) return "a header value contains a control character";
        for (size_t k = 0; k < sizeof reserved / sizeof *reserved; k++)
            if (same_word(c->headers[i].name, reserved[k])) return "the headers that frame a request cannot be set";
    }
    return NULL;
}

#ifndef _WIN32

typedef struct {
    HttpCall *call;
    HttpReply *reply;
    bool too_large;
    bool headers_done;
} Transfer;

static size_t on_body(char *data, size_t size, size_t n, void *arg) {
    Transfer *t = arg;
    if (t->reply->body.len + size * n > MAX_REPLY) return t->too_large = true, 0;
    buf_putn(&t->reply->body, data, size * n);
    return size * n;
}

static size_t on_header(char *data, size_t size, size_t n, void *arg) {
    Transfer *t = arg;
    size_t len = size * n;
    /* A new status line replaces an interim response. */
    if (len >= 5 && memcmp(data, "HTTP/", 5) == 0) {
        const char *space = memchr(data, ' ', len);
        t->reply->headers.n = 0;
        t->reply->status = 0;
        for (const char *d = space ? space + 1 : data + len; d < data + len && *d >= '0' && *d <= '9' && t->reply->status < 1000; d++)
            t->reply->status = t->reply->status * 10 + (*d - '0');
        return len;
    }
    if (len <= 2 && (data[0] == '\r' || data[0] == '\n')) t->headers_done = t->reply->status >= 200;
    char *colon = memchr(data, ':', len);
    if (!colon || t->reply->headers.n >= 1000) return len;
    size_t name = (size_t)(colon - data), from = name + 1, to = len;
    while (from < to && (data[from] == ' ' || data[from] == '\t')) from++;
    while (to > from && strchr(" \t\r\n", data[to - 1])) to--;
    char *key = arena_strn(data, name);
    for (char *c = key; *c; c++)
        if (*c >= 'A' && *c <= 'Z') *c = (char)(*c + 32);
    const char *value = arena_strn(data + from, to - from);
    if (utf8_count(key, name) < 0 || utf8_count(value, to - from) < 0) return len;
    for (int i = 0; i < t->reply->headers.n; i++)
        if (strcmp(t->reply->headers.v[i].name, key) == 0) {
            t->reply->headers.v[i].value = arena_printf("%s, %s", t->reply->headers.v[i].value, value);
            return len;
        }
    Header h = {key, value};
    vec_push(t->reply->headers, h);
    return len;
}

/* libcurl asks for the next piece of an upload. */
static size_t on_read(char *out, size_t size, size_t n, void *arg) {
    Transfer *t = arg;
    int64_t k = t->call->read(t->call->read_ctx, out, size * n);
    return k < 0 ? 0x10000000 : (size_t)k; /* CURL_READFUNC_ABORT */
}

static int on_progress(void *arg, int64_t a, int64_t b, int64_t c, int64_t d) {
    Transfer *t = arg;
    (void)a, (void)b, (void)c, (void)d;
    return t->call->cancelled(t->call->ctx);
}

static const char *unavailable(void) {
    pthread_once(&curl_once, load_curl);
    return curl.ready ? NULL : "libcurl is not installed, and requests need it";
}

const char *http_library(void) { return unavailable() ? "" : curl.version(); }

/* Set up a transfer. `list` receives header memory to free afterwards. */
static bool configure(void *h, Transfer *t, char *message, void **list) {
    HttpCall *c = t->call;
    bool ok = true, typed = false;
#define SET(...) ok &= curl.easy_setopt(h, __VA_ARGS__) == 0
#define ADD(text)                                      \
    do {                                               \
        void *longer = curl.slist_append(*list, text); \
        ok &= longer != NULL;                          \
        if (longer) *list = longer;                    \
    } while (0)
    for (int i = 0; i < c->nheaders; i++) {
        const char *v = c->headers[i].value;
        ADD(arena_printf(*v ? "%s: %s" : "%s;%s", c->headers[i].name, v));
        typed |= same_word(c->headers[i].name, "content-type");
    }
    /* Send what the program asked for and nothing it did not. */
    if (!typed) ADD("Content-Type:");
    ADD("Expect:");
    SET(OPT_URL, c->url);
    SET(OPT_PROTOCOLS, (long)(PROTOCOL_HTTP | PROTOCOL_HTTPS));
    SET(OPT_FOLLOWLOCATION, 0L); /* a redirect may lead to a host that was not granted */
    SET(OPT_PATH_AS_IS, 1L);
    SET(OPT_NOSIGNAL, 1L);
    SET(OPT_TIMEOUT_MS, (long)(c->timeout_ms > 86400000 ? 86400000 : c->timeout_ms));
    SET(OPT_ERRORBUFFER, message);
    SET(OPT_WRITEFUNCTION, on_body);
    SET(OPT_WRITEDATA, (void *)t);
    SET(OPT_HEADERFUNCTION, on_header);
    SET(OPT_HEADERDATA, (void *)t);
    SET(OPT_XFERINFOFUNCTION, on_progress);
    SET(OPT_XFERINFODATA, (void *)t);
    SET(OPT_NOPROGRESS, 0L);
    curl.easy_setopt(h, OPT_SUPPRESS_CONNECT_HEADERS, 1L); /* absent before 7.54 */
    if (c->read) {
        SET(OPT_UPLOAD, 1L);
        SET(OPT_READFUNCTION, on_read);
        SET(OPT_READDATA, (void *)t);
        SET(OPT_INFILESIZE_LARGE, c->upload_size);
    } else if (c->body_len || (strcmp(c->method, "GET") != 0 && strcmp(c->method, "HEAD") != 0)) {
        SET(OPT_POSTFIELDSIZE_LARGE, (int64_t)c->body_len);
        SET(OPT_POSTFIELDS, c->body);
    }
    if (strcmp(c->method, "HEAD") == 0) SET(OPT_NOBODY, 1L);
    else SET(OPT_CUSTOMREQUEST, c->method);
    SET(OPT_HTTPHEADER, *list);
#undef SET
#undef ADD
    return ok;
}

static const char *describe(Transfer *t, const char *message, int code) {
    if (t->too_large) return "the response is larger than 64 MB";
    return arena_printf("%s", *message ? message : curl.easy_strerror(code));
}

const char *http_send(HttpCall *c, HttpReply *r) {
    const char *missing = unavailable();
    if (missing) return missing;
    void *h = curl.easy_init();
    if (!h) return "libcurl could not start a request";
    Transfer t = {.call = c, .reply = r};
    char message[ERROR_SIZE] = {0};
    void *list = NULL;
    bool ok = configure(h, &t, message, &list);
    int code = ok ? curl.easy_perform(h) : -1;
    if (code == 0) curl.easy_getinfo(h, INFO_RESPONSE_CODE, &r->status);
    curl.easy_cleanup(h);
    curl.slist_free_all(list);
    if (!ok) return "libcurl did not accept the request";
    return code == 0 && !t.too_large ? NULL : describe(&t, message, code);
}

/* ---- streams ---- */

struct HttpStream {
    HttpCall call;
    HttpReply reply; /* the body holds what has arrived and was not yet taken */
    Transfer t;
    char message[ERROR_SIZE];
    void *easy, *multi, *list;
    bool announced, done;
    int code;
};

/* libcurl's CURLMsg */
typedef struct {
    int msg;
    void *easy;
    union {
        void *whatever;
        int result;
    } data;
} Message;

HttpStream *http_open(HttpCall *c, const char **error) {
    if ((*error = unavailable())) return NULL;
    HttpStream *s = xmalloc(sizeof *s);
    memset(s, 0, sizeof *s);
    s->call = *c;
    s->t = (Transfer){.call = &s->call, .reply = &s->reply};
    s->easy = curl.easy_init();
    s->multi = curl.multi_init();
    if (s->easy && s->multi && configure(s->easy, &s->t, s->message, &s->list) &&
        curl.multi_add_handle(s->multi, s->easy) == 0)
        return s;
    http_close(s);
    *error = "libcurl did not accept the request";
    return NULL;
}

HttpStep http_next(HttpStream *s, HttpReply *r, const char **error) {
    for (;;) {
        /* A response without a body has its headers only when it is done. */
        if (!s->announced && (s->t.headers_done || (s->done && s->code == 0))) {
            s->announced = true;
            r->status = s->reply.status;
            r->headers.v = s->reply.headers.v; /* handed over */
            r->headers.n = s->reply.headers.n;
            memset(&s->reply.headers, 0, sizeof s->reply.headers);
            return HTTP_STARTED;
        }
        if (s->announced && s->reply.body.len) {
            r->body = s->reply.body;
            memset(&s->reply.body, 0, sizeof s->reply.body);
            return HTTP_DATA;
        }
        if (s->done) {
            if (s->code == 0) return HTTP_FINISHED;
            *error = describe(&s->t, s->message, s->code);
            return HTTP_FAILED;
        }
        if (s->call.cancelled(s->call.ctx)) return *error = "cancelled", HTTP_FAILED;
        int running = 0, left = 0;
        if (curl.multi_perform(s->multi, &running) != 0) return *error = "libcurl failed", HTTP_FAILED;
        for (Message *m; (m = curl.multi_info_read(s->multi, &left));)
            if (m->msg == 1) s->done = true, s->code = m->data.result;
        if (!s->done && !s->reply.body.len) curl.multi_wait(s->multi, NULL, 0, 50, NULL);
    }
}

void http_close(HttpStream *s) {
    if (s->multi && s->easy) curl.multi_remove_handle(s->multi, s->easy);
    if (s->easy) curl.easy_cleanup(s->easy);
    if (s->multi) curl.multi_cleanup(s->multi);
    if (s->list) curl.slist_free_all(s->list);
    buf_free(&s->reply.body);
    free(s->reply.headers.v);
    free(s);
}

#endif
