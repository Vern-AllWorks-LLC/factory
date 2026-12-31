/* Factory: regular expressions and dates as functions of the standard library.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include "patterns.h"

#include <stdlib.h>
#include <string.h>

#include "dates.h"
#include "regex.h"

/* A pattern in use, by its text. */
typedef struct Pattern {
    struct Pattern *next;
    Regex *regex;
    size_t n;
    char text[];
} Pattern;

static void drop_patterns(Pattern *p) {
    for (Pattern *next; p; p = next) {
        next = p->next;
        regex_free(p->regex);
        free(p);
    }
}

void patterns_free(Interp *in) {
    drop_patterns(in->patterns);
    in->patterns = NULL;
}

static Regex *pattern_of(Interp *in, Obj *text) {
    int kept = 0;
    for (Pattern **at = &in->patterns; *at; at = &(*at)->next) {
        Pattern *p = *at;
        if (p->n == (size_t)text->n && memcmp(p->text, text->u.s, p->n) == 0) {
            *at = p->next;
            p->next = in->patterns;
            in->patterns = p;
            return p->regex;
        }
        /* A program that makes up patterns keeps the last ones. */
        if (++kept == 32) {
            drop_patterns(p->next);
            p->next = NULL;
        }
    }
    const char *error;
    int place;
    charge(in, (uint64_t)text->n);
    Regex *r = regex_new(text->u.s, (size_t)text->n, &error, &place);
    if (!r) bad_argument(in, arena_printf("the pattern is malformed at character %d: %s", (int)utf8_count(text->u.s, (size_t)place) + 1, error));
    Pattern *p = xmalloc(sizeof *p + (size_t)text->n + 1);
    p->n = (size_t)text->n;
    p->regex = r;
    memcpy(p->text, text->u.s, p->n);
    p->next = in->patterns;
    in->patterns = p;
    return r;
}

static void work(void *ctx, uint64_t steps) { charge(ctx, steps); }

static bool find(Interp *in, Regex *r, Obj *t, size_t from, int64_t at[2 * REGEX_GROUPS]) {
    return from <= (size_t)t->n && regex_find(r, t->u.s, (size_t)t->n, from, at, work, in);
}

static Value groups(Interp *in, Regex *r, Obj *t, const int64_t *at) {
    Value v = new_list(in, regex_groups(r));
    for (int i = 0; i < regex_groups(r); i++) {
        bool took = at[2 * i] >= 0 && at[2 * i + 1] >= 0;
        v.u.o->u.v[i] = new_text(in, took ? t->u.s + at[2 * i] : "", took ? (size_t)(at[2 * i + 1] - at[2 * i]) : 0);
    }
    return v;
}

/* Where to look after a match: an empty one must not be found again. */
static size_t after(Obj *t, const int64_t *at) {
    size_t i = (size_t)at[1];
    if (at[1] > at[0]) return i;
    uint32_t cp;
    int k = i < (size_t)t->n ? utf8_decode((const unsigned char *)t->u.s + i, (size_t)t->n - i, &cp) : 0;
    return i + (size_t)(k ? k : 1);
}

bool pattern_matches(Interp *in, Obj *pattern, Obj *t) {
    int64_t at[2 * REGEX_GROUPS];
    return find(in, pattern_of(in, pattern), t, 0, at);
}

bool pattern_find(Interp *in, Obj *pattern, Obj *t, Value *out) {
    int64_t at[2 * REGEX_GROUPS];
    Regex *r = pattern_of(in, pattern);
    if (!find(in, r, t, 0, at)) return false;
    *out = groups(in, r, t, at);
    return true;
}

Value pattern_find_all(Interp *in, Obj *pattern, Obj *t) {
    int64_t at[2 * REGEX_GROUPS];
    Regex *r = pattern_of(in, pattern);
    Value list = new_list(in, 0);
    for (size_t from = 0; find(in, r, t, from, at); from = after(t, at)) list_push(in, list.u.o, groups(in, r, t, at));
    return list;
}

Value pattern_replace(Interp *in, Obj *pattern, Obj *t, Obj *with) {
    int64_t at[2 * REGEX_GROUPS];
    Regex *r = pattern_of(in, pattern);
    Value out = new_text(in, "", 0);
    size_t done = 0;
    for (size_t from = 0; find(in, r, t, from, at); from = after(t, at)) {
        text_add(in, out.u.o, t->u.s + done, (size_t)at[0] - done);
        for (int64_t i = 0; i < with->n; i++) {
            const char *s = with->u.s + i, *dollar = memchr(s, '$', (size_t)(with->n - i));
            size_t plain = dollar ? (size_t)(dollar - s) : (size_t)(with->n - i);
            text_add(in, out.u.o, s, plain);
            i += (int64_t)plain;
            if (!dollar) break;
            char next = dollar[1]; /* a text ends with a zero */
            if (next < '0' || next > '9') {
                text_add(in, out.u.o, "$", 1);
                i += next == '$';
                continue;
            }
            int g = next - '0';
            i++;
            if (g < regex_groups(r) && at[2 * g] >= 0 && at[2 * g + 1] >= 0) text_add(in, out.u.o, t->u.s + at[2 * g], (size_t)(at[2 * g + 1] - at[2 * g]));
        }
        done = (size_t)at[1];
    }
    text_add(in, out.u.o, t->u.s + done, (size_t)t->n - done);
    return out;
}

/* ---- dates ---- */

static int64_t in_range(Interp *in, int64_t ms) {
    if (ms < DATE_FIRST || ms > DATE_LAST) bad_argument(in, "a date must be in the years 1 to 9999");
    return ms;
}

Value date_text(Interp *in, int64_t ms) {
    Buf b = {0};
    date_format(&b, in_range(in, ms));
    Value r = new_text(in, buf_str(&b), b.len);
    buf_free(&b);
    return r;
}

bool date_of_text(Obj *t, int64_t *ms) { return strlen(t->u.s) == (size_t)t->n && date_parse(t->u.s, ms); }

Value date_record(Interp *in, int64_t ms) {
    DateParts d = date_split(in_range(in, ms));
    int64_t part[] = {d.year, d.month, d.day, d.hour, d.minute, d.second, d.millisecond};
    Value r = new_agg(in, 0, 7);
    for (int i = 0; i < 7; i++) r.u.o->u.v[i] = v_int(part[i]);
    return r;
}

bool date_of_record(Obj *o, int64_t *ms) {
    int64_t p[7];
    for (int i = 0; i < 7; i++) p[i] = o->u.v[i].u.i;
    DateParts d = {p[0], p[1], p[2], p[3], p[4], p[5], p[6]};
    return date_join(&d, ms);
}

int64_t date_day(Interp *in, int64_t ms) { return date_weekday(in_range(in, ms)); }
