/* Factory: the language of proofs, and a checker for them.
 *
 * prove.c searches for proofs, which takes heuristics and a lot of code. What
 * it finds is a certificate, and only verify.c decides whether that is a proof.
 * The two share these definitions and no reasoning, so a mistake in the search
 * can lose a proof but cannot make a false one pass.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_VERIFY_H
#define FACTORY_VERIFY_H

#include "util.h"

/* An opaque value. Terms are equal exactly when they are the same pointer. */
typedef struct Term {
    const char *key;
    int id;
    bool literal; /* a text literal: different literals are different values */
    struct Term *next;
    struct Term *part_of; /* a value that contains this one; used for recursion */
} Term;

typedef struct {
    Term *t;
    int64_t coef;
} Part;

/* Bounds such as 1 - (least Int) need more than 64 bits. */
__extension__ typedef __int128 Wide;

/* c + the sum of coef * t, over integers. Parts are sorted by term id, and no
 * coefficient is zero. */
typedef struct {
    Wide c;
    int n;
    Part *v;
} Lin;

typedef enum { F_TRUE, F_FALSE, F_LE, F_EQ, F_ATOM, F_NOT, F_AND, F_OR } FormKind;

typedef struct Form {
    FormKind k;
    Lin *lin; /* F_LE: lin <= 0; F_EQ: lin == 0 */
    Term *t;  /* F_ATOM */
    struct Form *a, *b;
} Form;

typedef struct Facts {
    Form *f;
    struct Facts *next;
} Facts;

/* A line of linear reasoning. Each has the form "lin <= 0". */
typedef struct {
    Lin *known;       /* a line taken from the facts, or NULL */
    int a, b;         /* otherwise: ka * line a + kb * line b, with ka and kb above zero */
    Wide ka, kb;
    Wide divisor;     /* then divided by this, rounding the constant up */
} Line;

/* A refutation: a reason why the facts so far cannot all hold. */
typedef struct Cert {
    enum { CERT_CLASH, CERT_LINES, CERT_SPLIT } k;
    /* CLASH: a formula is known both ways, or a constant is known to be wrong. */
    /* LINES: the last line says that a constant above zero is at most zero. */
    Line *lines;
    int nlines;
    /* SPLIT: one of two cases must hold, and each is refuted. */
    Form *f;
    bool sense; /* f is known to be true, or to be false */
    struct Cert *left, *right;
} Cert;

/* Whether the certificate shows that the goal follows from the facts. */
bool verify(Facts *facts, Form *goal, Cert *c);

#endif
