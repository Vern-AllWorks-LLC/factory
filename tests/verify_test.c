/* Factory: attacks on the proof checker. Usage: verify_test [ROUNDS] [SEED]
 *
 * Makes small random problems over three integers and two conditions, whose
 * truth can be settled by trying every value. Checks that
 *   - the search never yields a certificate that the checker turns down,
 *   - no certificate is accepted for a goal that has a counterexample, also
 *     when it was made for a similar problem or has been damaged.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include "../src/prove.c"

#include <stdio.h>

#include "../src/host.h"

#define VARS 3
#define BOOLS 2
#define RANGE 4 /* values from -RANGE to RANGE */

static uint64_t seed;
static int pick(int n) { return (int)(next_random(&seed) % (uint64_t)n); }

static Term *var[VARS], *cond[BOOLS];

static Lin *random_lin(void) {
    Lin *l = lin_const(pick(13) - 6);
    for (int i = 0; i < VARS; i++)
        if (pick(2)) l = lin_combine(l, 1, lin_term(var[i]), pick(7) - 3);
    return l;
}

static Form *random_form(int depth) {
    switch (pick(depth ? 7 : 4)) {
    case 0: case 1: return f_le0(random_lin());
    case 2: return f_eq0(random_lin());
    case 3: return form(F_ATOM, NULL, cond[pick(BOOLS)], NULL, NULL);
    case 4: return form(F_NOT, NULL, NULL, random_form(depth - 1), NULL);
    case 5: return form(F_AND, NULL, NULL, random_form(depth - 1), random_form(depth - 1));
    default: return form(F_OR, NULL, NULL, random_form(depth - 1), random_form(depth - 1));
    }
}

static bool holds(Form *f, const int *x, int bools) {
    switch (f->k) {
    case F_TRUE: return true;
    case F_FALSE: return false;
    case F_NOT: return !holds(f->a, x, bools);
    case F_AND: return holds(f->a, x, bools) && holds(f->b, x, bools);
    case F_OR: return holds(f->a, x, bools) || holds(f->b, x, bools);
    case F_ATOM: return bools >> (f->t == cond[1]) & 1;
    default: {
        Wide sum = f->lin->c;
        for (int i = 0; i < f->lin->n; i++)
            for (int v = 0; v < VARS; v++)
                if (f->lin->v[i].t == var[v]) sum += (Wide)f->lin->v[i].coef * x[v];
        return f->k == F_LE ? sum <= 0 : sum == 0;
    }
    }
}

/* Whether some values make every fact true and the goal false. */
static bool counterexample(Facts *facts, Form *goal) {
    int x[VARS];
    for (x[0] = -RANGE; x[0] <= RANGE; x[0]++)
        for (x[1] = -RANGE; x[1] <= RANGE; x[1]++)
            for (x[2] = -RANGE; x[2] <= RANGE; x[2]++)
                for (int b = 0; b < 1 << BOOLS; b++) {
                    bool ok = !holds(goal, x, b);
                    for (Facts *f = facts; ok && f; f = f->next) ok = holds(f->f, x, b);
                    if (ok) return true;
                }
    return false;
}

static Facts *add(Facts *next, Form *f) {
    Facts *x = arena(sizeof *x);
    *x = (Facts){f, next};
    return x;
}

/* A copy with one detail changed somewhere. */
static Cert *damage(Cert *c) {
    Cert *d = arena(sizeof *d);
    *d = *c;
    if (c->k == CERT_SPLIT) {
        int what = pick(8);
        if (what < 3 && c->left) d->left = damage(c->left);
        else if (what < 6 && c->right) d->right = damage(c->right);
        else if (what == 6) d->sense = !c->sense;
        else d->left = c->right, d->right = c->left;
    } else if (c->k == CERT_LINES) {
        d->lines = arena((size_t)c->nlines * sizeof *d->lines);
        memcpy(d->lines, c->lines, (size_t)c->nlines * sizeof *d->lines);
        Line *l = &d->lines[pick(c->nlines)];
        switch (pick(6)) {
        case 0: l->divisor += pick(3) - 1; break;
        case 1: l->ka += pick(3) - 1; break;
        case 2: l->kb = -l->kb; break;
        case 3: l->a = pick(c->nlines + 1); break;
        case 4: l->known = random_lin(); break;
        default: d->nlines = pick(c->nlines + 1);
        }
    } else {
        d->k = CERT_LINES;
    }
    return d;
}

int main(int argc, char **argv) {
    int rounds = argc > 1 ? atoi(argv[1]) : 20000, proofs = 0, attacks = 0, missed = 0;
    seed = argc > 2 ? strtoull(argv[2], NULL, 10) : 1;
    for (int i = 0; i < VARS; i++) var[i] = fresh();
    for (int i = 0; i < BOOLS; i++) cond[i] = fresh();
    for (int round = 0; round < rounds; round++) {
        /* The bounds are facts too, so trying every value settles the question. */
        Facts *facts = NULL;
        for (int i = 0; i < VARS; i++) {
            facts = add(facts, f_le(lin_term(var[i]), lin_const(RANGE)));
            facts = add(facts, f_le(lin_const(-RANGE), lin_term(var[i])));
        }
        Facts *bounds = facts;
        for (int n = pick(6); n > 0; n--) facts = add(facts, random_form(2));
        Form *goal = random_form(2);
        work = 0;
        Cert *c = search(facts, goal);
        bool wrong = counterexample(facts, goal);
        if (!c) {
            missed += !wrong;
            continue;
        }
        proofs++;
        if (!verify(facts, goal, c)) return printf("round %d: the checker turned down a certificate\n", round), 1;
        if (wrong) return printf("round %d: a false goal was proved\n", round), 1;
        /* Use it, whole or damaged, for problems that it was not made for. */
        for (int k = 0; k < 12; k++) {
            Facts *other = bounds;
            for (Facts *f = facts; f != bounds; f = f->next)
                if (pick(3)) other = add(other, pick(4) ? f->f : random_form(1));
            Form *aim = pick(3) ? goal : random_form(1);
            if (!counterexample(other, aim)) continue;
            attacks++;
            if (verify(other, aim, pick(2) ? damage(c) : c))
                return printf("round %d: a certificate was accepted for a false goal\n", round), 1;
        }
    }
    printf("%d proofs accepted, %d attacks rejected, %d true goals not proved\n", proofs, attacks, missed);
    return proofs > rounds / 20 && attacks > rounds / 20 ? 0 : 1;
}
