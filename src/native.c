/* Factory: starting a compiled program.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include "native.h"

#include <stdlib.h>
#include <string.h>

#include "launch.h"
#include "query.h"
#include "testgen.h"

static void number_expr(NativeTables *t, Module *m, Expr *e) {
    e->home = m;
    e->number = t->exprs.n;
    vec_push(t->exprs, e);
    for (int i = 0; i < e->nargs; i++) number_expr(t, m, e->args[i]);
}

static void number_block(NativeTables *t, Module *m, Block *b) {
    for (int i = 0; i < b->n; i++) {
        Stmt *s = b->v[i];
        s->number = t->stmts.n;
        vec_push(t->stmts, s);
        if (s->e) number_expr(t, m, s->e);
        for (int j = 0; j < s->invariants.n; j++) number_expr(t, m, s->invariants.v[j].e);
        for (int j = 0; j < s->measure.n; j++) number_expr(t, m, s->measure.v[j]);
        number_block(t, m, &s->body);
        number_block(t, m, &s->els);
        for (int j = 0; j < s->arms.n; j++) number_block(t, m, &s->arms.v[j]->body);
    }
}

static void number_decl(NativeTables *t, Decl *d, bool tests) {
    if (d->foreign || d->opaque || (d->tparams.n && !d->generic)) return; /* has no code of its own */
    if (d->kind != D_FN && !(tests && d->kind == D_TEST)) return;
    d->number = t->decls.n;
    vec_push(t->decls, d);
    for (int i = 0; i < d->contracts.n; i++) number_expr(t, d->mod, d->contracts.v[i].e);
    number_block(t, d->mod, &d->body);
}

void native_tables(Program *p, bool tests, NativeTables *t) {
    for (int i = 0; i < p->mods.n; i++)
        for (int j = 0; j < p->mods.v[i]->decls.n; j++) number_decl(t, p->mods.v[i]->decls.v[j], tests);
    for (int i = 0; i < p->instances.n; i++) number_decl(t, p->instances.v[i], tests);
}

static const NativeImage *image;

static int start(int argc, char **argv) {
    memory_files = image->files;
    memory_file_count = image->nfiles;
    Program *p = load_program(image->files[0].path, NULL);
    check_program(p);
    NativeTables t = {0};
    char hash[65];
    if (!p->errors) native_tables(p, image->tests, &t);
    program_hash(p, hash);
    if (p->errors || t.decls.n != image->nfunctions || t.exprs.n != image->nexprs || t.stmts.n != image->nstmts ||
        strcmp(hash, image->program_hash) != 0) {
        fputs("factory: this program does not match its own source; build it again\n", stderr);
        return 70;
    }
    for (int i = 0; i < t.decls.n; i++) t.decls.v[i]->native = image->functions[i];
    for (int i = 0; i < t.decls.n; i++) image->decls[i] = t.decls.v[i];
    for (int i = 0; i < t.exprs.n; i++) image->exprs[i] = t.exprs.v[i];
    for (int i = 0; i < t.stmts.n; i++) image->stmts[i] = t.stmts.v[i];
    Options o = {.cases = 100, .quiet = true};
    host_init(&o.host);
    if (image->tests) {
        int bad = parse_options(&o, argc - 1, argv + 1, " json cases seed ");
        if (bad) return bad;
        Buf b = {0};
        int r = run_tests(p, o.cases, o.seed, NULL, o.json, &b);
        emit(&b);
        return r;
    }
    char **options = arena(((size_t)image->noptions + 1) * sizeof *options);
    for (int i = 0; i < image->noptions; i++) options[i] = arena_strn(image->options[i], strlen(image->options[i]));
    int bad = parse_options(&o, image->noptions, options, RUN_OPTIONS);
    if (bad) return bad;
    /* Whoever built the program decided what it may do. Its arguments are its own. */
    o.rest = argv + 1;
    o.nrest = argc > 0 ? argc - 1 : 0;
    int r = cmd_run(&o, p);
    host_free(&o.host);
    return r;
}

int native_main(const NativeImage *i, int argc, char **argv) {
    image = i;
    return on_big_stack(start, argc, argv);
}
