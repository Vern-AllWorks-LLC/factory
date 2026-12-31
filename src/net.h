/* Factory: HTTP requests.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_NET_H
#define FACTORY_NET_H

#include "util.h"

typedef struct {
    const char *name, *value;
} Header;

typedef struct {
    const char *method, *url;
    Header *headers;
    int nheaders;
    const char *body;
    size_t body_len;
    int64_t timeout_ms;
    /* If set, the body is what this returns, piece by piece: 0 at the end, -1 on failure. */
    int64_t (*read)(void *read_ctx, char *out, size_t n);
    void *read_ctx;
    int64_t upload_size;
    bool (*cancelled)(void *ctx);
    void *ctx;
} HttpCall;

typedef struct {
    long status;
    VEC(Header) headers; /* lower-case names, repeats joined with ", " */
    Buf body;
} HttpReply;

/* What requests are sent with, as names and versions: "libcurl/8.12.1 OpenSSL/3.5.5".
 * Empty if it is part of the system, or missing. */
const char *http_library(void);
/* Split a URL into the authority that a grant must name. `host` gets the
 * lower-case host, with the port if it is not the usual one for the scheme.
 * Returns an error message, or NULL. */
const char *url_host(const char *url, Buf *host);
/* Why a request cannot be sent as given, or NULL. */
const char *http_invalid(HttpCall *c);
/* A response read as it arrives. The call's text and body must stay valid until http_close. */
typedef struct HttpStream HttpStream;
typedef enum { HTTP_STARTED, HTTP_DATA, HTTP_FINISHED, HTTP_FAILED } HttpStep;
HttpStream *http_open(HttpCall *c, const char **error);
/* STARTED fills in the status and headers, DATA the body, FAILED the error. */
HttpStep http_next(HttpStream *s, HttpReply *r, const char **error);
void http_close(HttpStream *s);

/* Returns an error message, or NULL. */
const char *http_send(HttpCall *c, HttpReply *r);

#endif
