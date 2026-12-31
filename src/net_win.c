/* Factory: HTTP on Windows, through WinHTTP, which is part of the system.
 *
 * WinHTTP's simple interface blocks. So each exchange has a thread that does
 * the blocking, and whoever wants the result waits for it in short steps, and
 * can give up by closing the request.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include "net.h"

#include <windows.h>

#include <process.h>
#include <stdlib.h>
#include <string.h>
#include <winhttp.h>

#include "os.h"

#define MAX_REPLY ((size_t)64 << 20)
#define MAX_WAITING ((size_t)1 << 20) /* read ahead of a slow reader */

struct HttpStream {
    HttpCall call;
    Heap *heap;
    HINTERNET session, connection, request;
    wchar_t *method, *path, *headers;
    bool tls;
    int64_t deadline;
    HANDLE thread;
    CRITICAL_SECTION lock;
    CONDITION_VARIABLE changed;
    /* Under the lock: */
    HttpReply reply; /* the body holds what has arrived and was not yet taken */
    bool started, done, stop;
    DWORD error;
    /* Only for the reader: */
    bool announced;
};

static wchar_t *widen(const char *s, int n) {
    int k = MultiByteToWideChar(CP_UTF8, 0, s, n, NULL, 0);
    wchar_t *w = xmalloc((size_t)(k + 1) * sizeof *w);
    MultiByteToWideChar(CP_UTF8, 0, s, n, w, k);
    w[k] = 0;
    return w;
}

static const char *describe(DWORD e) {
    switch (e) {
    case ERROR_WINHTTP_TIMEOUT: return "timed out";
    case ERROR_WINHTTP_NAME_NOT_RESOLVED: return "could not resolve the host";
    case ERROR_WINHTTP_CANNOT_CONNECT: return "could not connect to the server";
    case ERROR_WINHTTP_CONNECTION_ERROR: return "the connection was closed";
    case ERROR_WINHTTP_SECURE_FAILURE: return "SSL certificate problem";
    case ERROR_READ_FAULT: return "the file could not be read";
    default: return arena_printf("WinHTTP error %lu", (unsigned long)e);
    }
}

/* Take the header block apart. The first line is the status. */
static void read_headers(HttpStream *s) {
    DWORD size = 0, status = 0, n = sizeof status;
    WinHttpQueryHeaders(s->request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &n, NULL);
    s->reply.status = (long)status;
    WinHttpQueryHeaders(s->request, WINHTTP_QUERY_RAW_HEADERS_CRLF, NULL, NULL, &size, NULL);
    wchar_t *w = xmalloc(size + sizeof *w);
    if (!WinHttpQueryHeaders(s->request, WINHTTP_QUERY_RAW_HEADERS_CRLF, NULL, w, &size, NULL)) size = 0;
    int k = WideCharToMultiByte(CP_UTF8, 0, w, (int)(size / sizeof *w), NULL, 0, NULL, NULL);
    char *text = arena((size_t)k + 1);
    WideCharToMultiByte(CP_UTF8, 0, w, (int)(size / sizeof *w), text, k, NULL, NULL);
    free(w);
    for (char *line = strstr(text, "\r\n"); line; line = strstr(line, "\r\n")) {
        line += 2;
        size_t len = strcspn(line, "\r\n");
        char *colon = memchr(line, ':', len);
        if (!colon || s->reply.headers.n >= 1000) continue;
        char *from = colon + 1, *to = line + len;
        while (from < to && (*from == ' ' || *from == '\t')) from++;
        while (to > from && (to[-1] == ' ' || to[-1] == '\t')) to--;
        char *key = arena_strn(line, (size_t)(colon - line));
        for (char *c = key; *c; c++)
            if (*c >= 'A' && *c <= 'Z') *c = (char)(*c + 32);
        const char *value = arena_strn(from, (size_t)(to - from));
        int at = 0;
        while (at < s->reply.headers.n && strcmp(s->reply.headers.v[at].name, key) != 0) at++;
        if (at < s->reply.headers.n) {
            s->reply.headers.v[at].value = arena_printf("%s, %s", s->reply.headers.v[at].value, value);
        } else {
            Header h = {key, value};
            vec_push(s->reply.headers, h);
        }
    }
}

static bool write_all(HttpStream *s, const char *data, size_t n) {
    for (DWORD k; n > 0; data += k, n -= k)
        if (!WinHttpWriteData(s->request, data, n > 1u << 20 ? 1u << 20 : (DWORD)n, &k)) return false;
    return true;
}

static bool exchange(HttpStream *s) {
    HttpCall *c = &s->call;
    uint64_t total = c->read ? (uint64_t)c->upload_size : c->body_len;
    if (!WinHttpSendRequest(s->request, s->headers, (DWORD)-1, WINHTTP_NO_REQUEST_DATA, 0,
                            total > MAXDWORD ? WINHTTP_IGNORE_REQUEST_TOTAL_LENGTH : (DWORD)total, 0))
        return false;
    if (c->read) {
        char tmp[65536];
        int64_t k;
        while ((k = c->read(c->read_ctx, tmp, sizeof tmp)) > 0)
            if (!write_all(s, tmp, (size_t)k)) return false;
        if (k < 0) return SetLastError(ERROR_READ_FAULT), false;
    } else if (!write_all(s, c->body, c->body_len)) {
        return false;
    }
    if (!WinHttpReceiveResponse(s->request, NULL)) return false;
    EnterCriticalSection(&s->lock);
    read_headers(s);
    s->started = true;
    WakeAllConditionVariable(&s->changed);
    LeaveCriticalSection(&s->lock);
    for (;;) {
        char tmp[16384];
        DWORD ready = 0, k = 0;
        if (!WinHttpQueryDataAvailable(s->request, &ready)) return false;
        if (ready == 0) return true;
        if (!WinHttpReadData(s->request, tmp, ready < sizeof tmp ? ready : sizeof tmp, &k)) return false;
        EnterCriticalSection(&s->lock);
        buf_putn(&s->reply.body, tmp, k);
        WakeAllConditionVariable(&s->changed);
        while (s->reply.body.len > MAX_WAITING && !s->stop) SleepConditionVariableCS(&s->changed, &s->lock, INFINITE);
        bool stop = s->stop;
        LeaveCriticalSection(&s->lock);
        if (stop) return SetLastError(ERROR_WINHTTP_OPERATION_CANCELLED), false;
    }
}

static unsigned __stdcall worker(void *arg) {
    HttpStream *s = arg;
    heap_use(s->heap);
    DWORD error = exchange(s) ? 0 : GetLastError();
    EnterCriticalSection(&s->lock);
    s->error = error;
    s->done = true;
    WakeAllConditionVariable(&s->changed);
    LeaveCriticalSection(&s->lock);
    return 0;
}

HttpStream *http_open(HttpCall *c, const char **error) {
    HttpStream *s = xmalloc(sizeof *s);
    memset(s, 0, sizeof *s);
    s->call = *c;
    s->heap = heap_current();
    InitializeCriticalSection(&s->lock);
    InitializeConditionVariable(&s->changed);
    /* url_host has accepted the URL, so its parts are where they seem to be. */
    s->tls = strncmp(c->url, "https", 5) == 0;
    const char *host = strstr(c->url, "://") + 3;
    size_t n = strcspn(host, ":/?");
    long port = host[n] == ':' ? strtol(host + n + 1, NULL, 10) : s->tls ? 443 : 80;
    const char *path = host + strcspn(host, "/?");
    wchar_t *whost = widen(host, (int)n);
    s->path = widen(*path == '/' ? path : arena_printf("/%s", path), -1);
    s->method = widen(c->method, -1);
    Buf h = {0};
    for (int i = 0; i < c->nheaders; i++) buf_printf(&h, "%s: %s\r\n", c->headers[i].name, c->headers[i].value);
    if ((c->read ? (uint64_t)c->upload_size : c->body_len) > MAXDWORD)
        buf_printf(&h, "Content-Length: %llu\r\n", (unsigned long long)(c->read ? (uint64_t)c->upload_size : c->body_len));
    s->headers = widen(buf_str(&h), -1);
    buf_free(&h);
    int64_t ms = c->timeout_ms > 86400000 ? 86400000 : c->timeout_ms;
    s->deadline = os_monotonic_ms() + ms;
    /* A redirect may lead to a host that was not granted, and the rest was not asked for. */
    DWORD off = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
    s->session = WinHttpOpen(NULL, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (s->session) s->connection = WinHttpConnect(s->session, whost, (INTERNET_PORT)port, 0);
    if (s->connection)
        s->request = WinHttpOpenRequest(s->connection, s->method, s->path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                        (s->tls ? WINHTTP_FLAG_SECURE : 0) | WINHTTP_FLAG_ESCAPE_DISABLE | WINHTTP_FLAG_ESCAPE_DISABLE_QUERY);
    free(whost);
    bool ok = s->request && WinHttpSetOption(s->request, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof off) &&
              WinHttpSetTimeouts(s->request, (int)ms, (int)ms, (int)ms, (int)ms);
    if (ok) s->thread = (HANDLE)_beginthreadex(NULL, 0, worker, s, 0, NULL);
    if (ok && s->thread) return s;
    *error = describe(GetLastError());
    http_close(s);
    return NULL;
}

HttpStep http_next(HttpStream *s, HttpReply *r, const char **error) {
    HttpStep step = HTTP_FAILED;
    EnterCriticalSection(&s->lock);
    for (;;) {
        if (s->started && !s->announced) {
            s->announced = true;
            r->status = s->reply.status;
            r->headers.v = s->reply.headers.v; /* handed over */
            r->headers.n = s->reply.headers.n;
            memset(&s->reply.headers, 0, sizeof s->reply.headers);
            step = HTTP_STARTED;
            break;
        }
        if (s->announced && s->reply.body.len) {
            r->body = s->reply.body;
            memset(&s->reply.body, 0, sizeof s->reply.body);
            WakeAllConditionVariable(&s->changed);
            step = HTTP_DATA;
            break;
        }
        if (s->done) {
            if (s->error) *error = describe(s->error);
            else step = HTTP_FINISHED;
            break;
        }
        bool late = os_monotonic_ms() >= s->deadline;
        if (late || s->call.cancelled(s->call.ctx)) {
            *error = late ? "timed out" : "cancelled";
            break;
        }
        SleepConditionVariableCS(&s->changed, &s->lock, 50);
    }
    LeaveCriticalSection(&s->lock);
    return step;
}

void http_close(HttpStream *s) {
    EnterCriticalSection(&s->lock);
    s->stop = true;
    WakeAllConditionVariable(&s->changed);
    LeaveCriticalSection(&s->lock);
    /* This ends whatever the thread is waiting for. */
    if (s->request) WinHttpCloseHandle(s->request);
    if (s->thread) {
        WaitForSingleObject(s->thread, INFINITE);
        CloseHandle(s->thread);
    }
    if (s->connection) WinHttpCloseHandle(s->connection);
    if (s->session) WinHttpCloseHandle(s->session);
    DeleteCriticalSection(&s->lock);
    free(s->method);
    free(s->path);
    free(s->headers);
    buf_free(&s->reply.body);
    free(s->reply.headers.v);
    free(s);
}

/* WinHTTP is updated with Windows. */
const char *http_library(void) { return ""; }

const char *http_send(HttpCall *c, HttpReply *r) {
    const char *error = NULL;
    HttpStream *s = http_open(c, &error);
    if (!s) return error;
    for (;;) {
        HttpReply part = {0};
        HttpStep step = http_next(s, &part, &error);
        if (step == HTTP_STARTED) {
            r->status = part.status;
            r->headers.v = part.headers.v;
            r->headers.n = part.headers.n;
        }
        buf_putn(&r->body, part.body.p, part.body.len);
        buf_free(&part.body);
        if (r->body.len > MAX_REPLY) error = "the response is larger than 64 MB", step = HTTP_FAILED;
        if (step == HTTP_FAILED || step == HTTP_FINISHED) break;
    }
    http_close(s);
    return error;
}

#else
typedef int not_windows;
#endif
