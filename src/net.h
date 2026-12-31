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
    bool (*cancelled)(void *ctx);
    void *ctx;
} HttpCall;

typedef struct {
    long status;
    VEC(Header) headers; /* lower-case names, repeats joined with ", " */
    Buf body;
} HttpReply;

/* Split a URL into the authority that a grant must name. `host` gets the
 * lower-case host, with the port if it is not the usual one for the scheme.
 * Returns an error message, or NULL. */
const char *url_host(const char *url, Buf *host);
/* Why a request cannot be sent as given, or NULL. */
const char *http_invalid(HttpCall *c);
/* Returns an error message, or NULL. */
const char *http_send(HttpCall *c, HttpReply *r);

#endif
