/* Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#define PERL_NO_GET_CONTEXT
#include "EXTERN.h"
#include "perl.h"
#include "XSUB.h"

#include "../../src/factory.h"

/* The callback runs on the thread that called, so it is this interpreter's. */
typedef struct {
#ifdef MULTIPLICITY
    pTHX;
#endif
    SV *host;
} Context;

static void answer(void *ctx, const char *function, const char *arguments, factory_reply *reply) {
    Context *c = (Context *)ctx;
#ifdef MULTIPLICITY
    pTHX = c->my_perl;
#endif
    dSP;
    int n;
    ENTER;
    SAVETMPS;
    PUSHMARK(SP);
    XPUSHs(sv_2mortal(newSVpv(function, 0)));
    XPUSHs(sv_2mortal(newSVpv(arguments, 0)));
    PUTBACK;
    n = call_sv(c->host, G_SCALAR | G_EVAL);
    SPAGAIN;
    if (SvTRUE(ERRSV)) {
        /* The newline only kept Perl from adding a line number. */
        STRLEN len;
        char *message = SvPVutf8(ERRSV, len);
        if (len && message[len - 1] == '\n') message[len - 1] = 0;
        factory_reply_error(reply, message);
        if (n) (void)POPs;
    } else {
        factory_reply_ok(reply, n ? SvPV_nolen(POPs) : "null");
    }
    PUTBACK;
    FREETMPS;
    LEAVE;
}

MODULE = Factory::Lang    PACKAGE = Factory::Lang    PREFIX = factory_

PROTOTYPES: DISABLE

const char *
factory_version()

void *
_load_file(path)
    const char *path
CODE:
    RETVAL = factory_load_file(path);
OUTPUT:
    RETVAL

void *
_load_text(name, text, modules)
    const char *name
    const char *text
    const char *modules
CODE:
    RETVAL = factory_load_text(name, text, modules);
OUTPUT:
    RETVAL

void
_unload(p)
    void *p
CODE:
    factory_unload((factory_program *)p);

int
_ok(p)
    void *p
CODE:
    RETVAL = factory_ok((factory_program *)p);
OUTPUT:
    RETVAL

const char *
_diagnostics(p)
    void *p
CODE:
    RETVAL = factory_diagnostics((factory_program *)p);
OUTPUT:
    RETVAL

const char *
_schema(p)
    void *p
CODE:
    RETVAL = factory_schema((factory_program *)p);
OUTPUT:
    RETVAL

SV *
_call(p, function, arguments, options, host)
    void *p
    const char *function
    const char *arguments
    const char *options
    SV *host
PREINIT:
    Context c;
    char *r;
CODE:
#ifdef MULTIPLICITY
    c.my_perl = aTHX;
#endif
    c.host = host;
    r = factory_call_with((factory_program *)p, function, arguments, options, SvOK(host) ? answer : NULL, &c);
    RETVAL = newSVpv(r, 0);
    factory_free(r);
OUTPUT:
    RETVAL
