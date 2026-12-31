/* Factory: HTTP requests.
 *
 * TLS belongs in a library that is maintained for it, so requests go through
 * libcurl. It is loaded when the first request is made: Factory builds and
 * runs without it, and only net.request then fails.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include "net.h"

#include <dlfcn.h>
#include <pthread.h>
#include <string.h>

#define MAX_REPLY ((size_t)64 << 20)

/* The parts of libcurl's stable binary interface that are used here. */
enum {
    OPT_WRITEDATA = 10001, OPT_URL = 10002, OPT_ERRORBUFFER = 10010, OPT_POSTFIELDS = 10015,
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
    void *(*slist_append)(void *, const char *);
    void (*slist_free_all)(void *);
    bool ready;
} curl;

static pthread_once_t curl_once = PTHREAD_ONCE_INIT;

static void load_curl(void) {
    static const char *const names[] = {"libcurl.so.4", "libcurl.so", "libcurl.4.dylib", "libcurl.dylib"};
    void *lib = NULL;
    for (size_t i = 0; !lib && i < sizeof names / sizeof *names; i++) lib = dlopen(names[i], RTLD_NOW | RTLD_LOCAL);
    if (!lib) return;
    bool ok = true;
    /* POSIX defines this conversion of an object pointer to a function pointer. */
#define LOAD(field, symbol) ok &= (*(void **)&curl.field = dlsym(lib, symbol)) != NULL
    LOAD(global_init, "curl_global_init");
    LOAD(easy_init, "curl_easy_init");
    LOAD(easy_setopt, "curl_easy_setopt");
    LOAD(easy_perform, "curl_easy_perform");
    LOAD(easy_getinfo, "curl_easy_getinfo");
    LOAD(easy_cleanup, "curl_easy_cleanup");
    LOAD(easy_strerror, "curl_easy_strerror");
    LOAD(slist_append, "curl_slist_append");
    LOAD(slist_free_all, "curl_slist_free_all");
#undef LOAD
    curl.ready = ok && curl.global_init(GLOBAL_DEFAULT) == 0;
}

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

typedef struct {
    HttpCall *call;
    HttpReply *reply;
    bool too_large;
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
    if (len >= 5 && memcmp(data, "HTTP/", 5) == 0) return t->reply->headers.n = 0, len;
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

static int on_progress(void *arg, int64_t a, int64_t b, int64_t c, int64_t d) {
    Transfer *t = arg;
    (void)a, (void)b, (void)c, (void)d;
    return t->call->cancelled(t->call->ctx);
}

const char *http_send(HttpCall *c, HttpReply *r) {
    pthread_once(&curl_once, load_curl);
    if (!curl.ready) return "libcurl is not installed, and net.request needs it";
    void *h = curl.easy_init();
    if (!h) return "libcurl could not start a request";
    Transfer t = {c, r, false};
    char message[ERROR_SIZE] = {0};
    void *list = NULL;
    bool ok = true, typed = false;
#define SET(...) ok &= curl.easy_setopt(h, __VA_ARGS__) == 0
#define ADD(text)                                      \
    do {                                               \
        void *longer = curl.slist_append(list, text);  \
        ok &= longer != NULL;                          \
        if (longer) list = longer;                     \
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
    SET(OPT_WRITEDATA, (void *)&t);
    SET(OPT_HEADERFUNCTION, on_header);
    SET(OPT_HEADERDATA, (void *)&t);
    SET(OPT_XFERINFOFUNCTION, on_progress);
    SET(OPT_XFERINFODATA, (void *)&t);
    SET(OPT_NOPROGRESS, 0L);
    curl.easy_setopt(h, OPT_SUPPRESS_CONNECT_HEADERS, 1L); /* absent before 7.54 */
    if (c->body_len || (strcmp(c->method, "GET") != 0 && strcmp(c->method, "HEAD") != 0)) {
        SET(OPT_POSTFIELDSIZE_LARGE, (int64_t)c->body_len);
        SET(OPT_POSTFIELDS, c->body);
    }
    if (strcmp(c->method, "HEAD") == 0) SET(OPT_NOBODY, 1L);
    else SET(OPT_CUSTOMREQUEST, c->method);
    SET(OPT_HTTPHEADER, list);
#undef SET
#undef ADD
    int code = ok ? curl.easy_perform(h) : -1;
    if (code == 0) curl.easy_getinfo(h, INFO_RESPONSE_CODE, &r->status);
    curl.easy_cleanup(h);
    curl.slist_free_all(list);
    if (!ok) return "libcurl did not accept the request";
    if (t.too_large) return "the response is larger than 64 MB";
    if (code == 0) return NULL;
    return arena_printf("%s", *message ? message : curl.easy_strerror(code));
}
