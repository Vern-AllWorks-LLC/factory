/* Factory: regular expressions.
 *
 * A pattern becomes a small program, and all ways of matching it are followed
 * side by side, one character at a time (Thompson 1968, Pike 1987). There is no
 * backtracking, so no text or pattern can make it take exponential time. What
 * cannot be done this way is left out: references to groups and lookaround.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include "regex.h"

#include <stdlib.h>
#include <string.h>

#define MAX_CODE 20000
#define MAX_REPEAT 1000

typedef enum { I_CHAR, I_ANY, I_CLASS, I_SPLIT, I_JUMP, I_SAVE, I_START, I_END, I_WORD, I_NOT_WORD, I_MATCH } Op;

typedef struct {
    Op op;
    int x, y; /* SPLIT prefers x; CLASS: ranges from x, y of them; SAVE: slot x */
    uint32_t c;
    bool not;
    uint64_t ascii[2]; /* which of the characters below 128 it takes */
} Inst;

typedef struct {
    uint32_t from, to;
} Range;

struct Regex {
    VEC(Inst) code;
    VEC(Range) ranges;
    int groups;
    int *ints; /* room for matching, made at the first use */
    int64_t *slots;
    bool fold; /* ignore the case of ASCII letters */
    bool run;  /* the pattern is one character, a class or `.`, and a `+` */
    uint64_t starts[2]; /* the characters below 128 that a match can begin with */
};

typedef struct {
    Regex *r;
    const char *s;
    size_t n, i;
    int depth;
    const char *error;
    int at;
} Parse;

static bool stop(Parse *p, const char *error, size_t at) {
    if (!p->error) p->error = error, p->at = (int)at;
    return false;
}

static int emit(Parse *p, Inst in) {
    if (p->r->code.n >= MAX_CODE) stop(p, "the pattern is too large", p->i);
    else vec_push(p->r->code, in);
    return p->r->code.n - 1;
}

static bool more(Parse *p) { return p->i < p->n; }
static char look(Parse *p, size_t k) { return p->i + k < p->n ? p->s[p->i + k] : 0; }

static uint32_t next_char(Parse *p) {
    uint32_t c = 0;
    int k = utf8_decode((const unsigned char *)p->s + p->i, p->n - p->i, &c);
    p->i += (size_t)(k ? k : 1);
    return c;
}

static void add_range(Parse *p, uint32_t from, uint32_t to) {
    Range x = {from, to};
    vec_push(p->r->ranges, x);
}

/* The ranges of \d, \w and \s, or of all other characters for \D, \W and \S. */
static bool add_named(Parse *p, char name) {
    static const Range digits[] = {{'0', '9'}}, words[] = {{'0', '9'}, {'A', 'Z'}, {'_', '_'}, {'a', 'z'}}, spaces[] = {{'\t', '\r'}, {' ', ' '}};
    const Range *v = (name | 32) == 'd' ? digits : (name | 32) == 'w' ? words : spaces;
    int n = (name | 32) == 'd' ? 1 : (name | 32) == 'w' ? 4 : 2;
    if (!strchr("dwsDWS", name)) return false;
    uint32_t from = 0;
    for (int i = 0; i < n; i++) {
        if (name & 32) add_range(p, v[i].from, v[i].to);
        else if (v[i].from > from) add_range(p, from, v[i].from - 1);
        from = v[i].to + 1;
    }
    if (!(name & 32)) add_range(p, from, 0x10ffff);
    return true;
}

/* What follows a backslash as one character. */
static bool escaped(Parse *p, uint32_t *c) {
    size_t at = p->i - 1;
    if (!more(p)) return stop(p, "a pattern cannot end with `\\`", at);
    *c = next_char(p);
    switch (*c) {
    case 'n': *c = '\n'; return true;
    case 't': *c = '\t'; return true;
    case 'r': *c = '\r'; return true;
    default: break;
    }
    if (*c >= '1' && *c <= '9') return stop(p, "references to groups are not supported", at);
    bool letter = (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || *c == '0';
    return letter ? stop(p, "unknown escape; use \\d \\w \\s \\b \\n \\t \\r, or \\ before a sign", at) : true;
}

static bool char_class(Parse *p) {
    size_t open = p->i - 1;
    Inst in = {.op = I_CLASS, .x = p->r->ranges.n};
    if (look(p, 0) == '^') in.not = true, p->i++;
    for (bool first = true; first || look(p, 0) != ']'; first = false) {
        if (!more(p)) return stop(p, "`[` is not closed", open);
        size_t at = p->i;
        uint32_t from = next_char(p), to;
        if (from == '\\') {
            if (more(p) && add_named(p, look(p, 0))) {
                p->i++;
                continue;
            }
            if (!escaped(p, &from)) return false;
        }
        to = from;
        if (look(p, 0) == '-' && look(p, 1) && look(p, 1) != ']') {
            p->i++;
            to = next_char(p);
            if (to == '\\' && !escaped(p, &to)) return false;
            if (to < from) return stop(p, "the range is upside down", at);
        }
        add_range(p, from, to);
        if (p->r->ranges.n > MAX_CODE) return stop(p, "the pattern is too large", at);
    }
    p->i++;
    in.y = p->r->ranges.n - in.x;
    emit(p, in);
    return !p->error;
}

static bool alternatives(Parse *p);

static bool atom(Parse *p) {
    size_t at = p->i;
    uint32_t c = next_char(p);
    switch (c) {
    case '.': emit(p, (Inst){.op = I_ANY}); break;
    case '^': emit(p, (Inst){.op = I_START}); break;
    case '$': emit(p, (Inst){.op = I_END}); break;
    case '[': return char_class(p);
    case '(': {
        int group = -1;
        if (look(p, 0) == '?') {
            if (look(p, 1) != ':') return stop(p, "only `(?:` can follow, or `(?i)` at the start", at);
            p->i += 2;
        } else {
            group = p->r->groups++;
            if (group >= REGEX_GROUPS) return stop(p, "at most 15 groups; use `(?:` where the text is not needed", at);
        }
        if (++p->depth > 200) return stop(p, "the pattern is nested too deeply", at);
        if (group >= 0) emit(p, (Inst){.op = I_SAVE, .x = 2 * group});
        if (!alternatives(p)) return false;
        if (look(p, 0) != ')') return stop(p, "`(` is not closed", at);
        p->i++;
        p->depth--;
        if (group >= 0) emit(p, (Inst){.op = I_SAVE, .x = 2 * group + 1});
        break;
    }
    case '*': case '+': case '?': return stop(p, "there is nothing to repeat; write `\\` before the sign to mean itself", at);
    case '\\': {
        char next = look(p, 0);
        if (next == 'b' || next == 'B') {
            p->i++;
            emit(p, (Inst){.op = next == 'b' ? I_WORD : I_NOT_WORD});
            break;
        }
        int first = p->r->ranges.n;
        if (more(p) && add_named(p, next)) {
            p->i++;
            emit(p, (Inst){.op = I_CLASS, .x = first, .y = p->r->ranges.n - first});
            break;
        }
        if (!escaped(p, &c)) return false;
        emit(p, (Inst){.op = I_CHAR, .c = c});
        break;
    }
    default: emit(p, (Inst){.op = I_CHAR, .c = c});
    }
    return !p->error;
}

/* {2}, {2,} or {2,5}, if that is what is here. */
static bool counts(Parse *p, int *low, int *high) {
    size_t i = p->i + 1;
    int v[2] = {0, 0}, k = 0;
    bool digits[2] = {false, false};
    for (; i < p->n && k < 2; i++) {
        char c = p->s[i];
        if (c >= '0' && c <= '9') {
            digits[k] = true;
            v[k] = v[k] > MAX_REPEAT ? v[k] : v[k] * 10 + (c - '0');
        } else if (c == ',' && k == 0) {
            k = 1;
        } else {
            break;
        }
    }
    if (i >= p->n || p->s[i] != '}' || !digits[0]) return false;
    *low = v[0];
    *high = k == 0 ? v[0] : digits[1] ? v[1] : -1;
    size_t at = p->i;
    p->i = i + 1;
    if (*low > MAX_REPEAT || *high > MAX_REPEAT) stop(p, "at most 1000 repetitions", at);
    if (*high >= 0 && *high < *low) stop(p, "the range is upside down", at);
    return true;
}

/* Copy the code from `start` to `end` to the end. */
static void again(Parse *p, int start, int end) {
    int shift = p->r->code.n - start;
    for (int i = start; i < end; i++) {
        Inst in = p->r->code.v[i];
        if (in.op == I_SPLIT || in.op == I_JUMP) in.x += shift, in.y += shift;
        emit(p, in);
        if (p->error) return;
    }
}

static void split_to(Parse *p, int at, int next, int away, bool lazy) {
    if (p->error) return;
    p->r->code.v[at].x = lazy ? away : next;
    p->r->code.v[at].y = lazy ? next : away;
}

static bool repeated(Parse *p) {
    int start = p->r->code.n;
    if (!atom(p)) return false;
    int low, high;
    char c = look(p, 0);
    if (c == '*') low = 0, high = -1, p->i++;
    else if (c == '+') low = 1, high = -1, p->i++;
    else if (c == '?') low = 0, high = 1, p->i++;
    else if (c != '{' || !counts(p, &low, &high)) return !p->error;
    bool lazy = look(p, 0) == '?';
    if (lazy) p->i++;
    if (!p->error && more(p) && strchr("*+?", look(p, 0))) return stop(p, "a repetition cannot be repeated; use a group", p->i);
    /* One copy of the code is kept aside, and the repetition is built after it. */
    int end = p->r->code.n, jump = emit(p, (Inst){.op = I_JUMP});
    int code = p->r->code.n;
    for (int i = 0; i < low && !p->error; i++) again(p, start, end);
    if (high < 0) {
        int top = emit(p, (Inst){.op = I_SPLIT});
        again(p, start, end);
        emit(p, (Inst){.op = I_JUMP, .x = top});
        split_to(p, top, top + 1, p->r->code.n, lazy);
    } else {
        int first = p->r->code.n, size = end - start + 1;
        for (int i = low; i < high && !p->error; i++) {
            emit(p, (Inst){.op = I_SPLIT});
            again(p, start, end);
        }
        for (int i = low; i < high && !p->error; i++) split_to(p, first + (i - low) * size, first + (i - low) * size + 1, p->r->code.n, lazy);
    }
    if (p->error) return false;
    /* Skip the copy. */
    (void)jump;
    for (int i = code; i < p->r->code.n; i++) {
        Inst in = p->r->code.v[i];
        if (in.op == I_SPLIT || in.op == I_JUMP) in.x -= code - start, in.y -= code - start;
        p->r->code.v[start + i - code] = in;
    }
    p->r->code.n -= code - start;
    return true;
}

static bool sequence(Parse *p) {
    while (more(p) && look(p, 0) != '|' && look(p, 0) != ')')
        if (!repeated(p)) return false;
    return !p->error;
}

/* a|b|c */
static bool alternatives(Parse *p) {
    int start = p->r->code.n;
    if (!sequence(p)) return false;
    VEC(int) ends = {0};
    while (look(p, 0) == '|' && more(p)) {
        p->i++;
        /* Make room for the split in front of what came last. */
        emit(p, (Inst){.op = I_JUMP});
        if (p->error) break;
        for (int i = p->r->code.n - 1; i > start; i--) {
            p->r->code.v[i] = p->r->code.v[i - 1];
            Inst *in = &p->r->code.v[i];
            if (in->op == I_SPLIT || in->op == I_JUMP) in->x++, in->y++;
        }
        int end = emit(p, (Inst){.op = I_JUMP});
        if (p->error) break;
        p->r->code.v[start] = (Inst){.op = I_SPLIT, .x = start + 1, .y = p->r->code.n};
        vec_push(ends, end);
        start = p->r->code.n;
        if (!sequence(p)) break;
    }
    for (int i = 0; !p->error && i < ends.n; i++) p->r->code.v[ends.v[i]].x = p->r->code.n;
    free(ends.v);
    return !p->error;
}

static void prepare(Regex *r);

Regex *regex_new(const char *pattern, size_t n, const char **error, int *at) {
    Regex *r = xmalloc(sizeof *r);
    memset(r, 0, sizeof *r);
    Parse p = {.r = r, .s = pattern, .n = n};
    r->groups = 1;
    if (n >= 4 && memcmp(pattern, "(?i)", 4) == 0) r->fold = true, p.i = 4;
    if (alternatives(&p) && more(&p)) stop(&p, "`)` has no `(`", p.i);
    emit(&p, (Inst){.op = I_MATCH});
    if (!p.error) return prepare(r), r;
    *error = p.error;
    *at = p.at;
    regex_free(r);
    return NULL;
}

void regex_free(Regex *r) {
    if (!r) return;
    free(r->code.v);
    free(r->ranges.v);
    free(r->ints);
    free(r->slots);
    free(r);
}

int regex_groups(const Regex *r) { return r->groups; }

/* ---- matching ---- */

/* The places in the program that are reached, in order of preference. */
typedef struct {
    int *dense, *sparse, n;
    int64_t *slots; /* of each place in the program */
} Places;

typedef struct {
    const Regex *r;
    const char *s;
    size_t n, at;
    int width; /* slots for each place */
    int *stack;
    int64_t *saved;
} Run;

static bool word_at(Run *u, size_t i) {
    if (i >= u->n) return false;
    char c = u->s[i];
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

static bool holds(Run *u, Op op) {
    if (op == I_START) return u->at == 0;
    if (op == I_END) return u->at == u->n;
    bool edge = (u->at > 0 && word_at(u, u->at - 1)) != word_at(u, u->at);
    return edge == (op == I_WORD);
}

/* Follow everything that takes no character, preferred ways first. The stack
 * holds places, and below zero, slots to put back. */
static uint64_t follow(Run *u, Places *p, int start, int64_t *slots) {
    int top = 0;
    uint64_t steps = 0;
    u->stack[top++] = start;
    while (top) {
        int pc = u->stack[--top];
        if (pc < 0) {
            slots[-pc - 1] = u->saved[--top];
            continue;
        }
        if (p->sparse[pc] < p->n && p->dense[p->sparse[pc]] == pc) continue;
        steps++;
        p->sparse[pc] = p->n;
        p->dense[p->n++] = pc;
        const Inst *in = &u->r->code.v[pc];
        switch (in->op) {
        case I_JUMP: u->stack[top++] = in->x; break;
        case I_SPLIT:
            u->stack[top++] = in->y;
            u->stack[top++] = in->x;
            break;
        case I_SAVE:
            u->saved[top++] = slots[in->x];
            u->stack[top++] = -in->x - 1;
            slots[in->x] = (int64_t)u->at;
            u->stack[top++] = pc + 1;
            break;
        case I_START: case I_END: case I_WORD: case I_NOT_WORD:
            if (holds(u, in->op)) u->stack[top++] = pc + 1;
            break;
        default: memcpy(p->slots + (size_t)pc * (size_t)u->width, slots, (size_t)u->width * sizeof *slots);
        }
    }
    return steps;
}

static uint32_t fold(uint32_t c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

static bool in_class(const Regex *r, const Inst *in, uint32_t c) {
    for (int i = 0; i < in->y; i++)
        if (c >= r->ranges.v[in->x + i].from && c <= r->ranges.v[in->x + i].to) return true;
    return false;
}

static bool is_in(const uint64_t set[2], uint32_t c) { return set[c >> 6] >> (c & 63) & 1; }

static bool takes_any(const Regex *r, const Inst *in, uint32_t c) {
    switch (in->op) {
    case I_CHAR: return in->c == c || (r->fold && fold(in->c) == fold(c));
    case I_ANY: return c != '\n';
    case I_CLASS: {
        bool hit = in_class(r, in, c);
        if (!hit && r->fold && c < 128) hit = in_class(r, in, fold(c)) || (c >= 'a' && c <= 'z' && in_class(r, in, c - 32));
        return hit != in->not;
    }
    default: return false;
    }
}

static bool takes(const Regex *r, const Inst *in, uint32_t c) { return c < 128 ? is_in(in->ascii, c) : takes_any(r, in, c); }

/* What a match can begin with: everything that is reached without a character.
 * A pattern that can match nothing, or looks at what is around, begins anywhere. */
static void find_starts(Regex *r) {
    int n = r->code.n, top = 0;
    int *stack = xmalloc(((size_t)n * 2 + 1) * sizeof *stack);
    bool *seen = xmalloc((size_t)n);
    memset(seen, 0, (size_t)n);
    stack[top++] = 0;
    while (top) {
        int pc = stack[--top];
        if (seen[pc]) continue;
        seen[pc] = true;
        const Inst *in = &r->code.v[pc];
        switch (in->op) {
        case I_CHAR: case I_ANY: case I_CLASS: r->starts[0] |= in->ascii[0], r->starts[1] |= in->ascii[1]; break;
        case I_SPLIT: stack[top++] = in->y, stack[top++] = in->x; break;
        case I_JUMP: stack[top++] = in->x; break;
        case I_SAVE: stack[top++] = pc + 1; break;
        default: r->starts[0] = r->starts[1] = UINT64_MAX; top = 0;
        }
    }
    free(stack);
    free(seen);
}

/* Prepare what makes matching faster, once the pattern is complete. */
static void prepare(Regex *r) {
    Inst *code = r->code.v;
    for (int i = 0; i < r->code.n; i++)
        for (uint32_t c = 0; c < 128; c++)
            if (takes_any(r, &code[i], c)) code[i].ascii[c >> 6] |= (uint64_t)1 << (c & 63);
    find_starts(r);
    /* x+ is written as x x*, which ends with a jump back to the choice. */
    r->run = r->code.n == 5 && code[0].op <= I_CLASS && code[1].op == I_SPLIT && code[1].x == 2 && code[1].y == 4 &&
             code[2].op == code[0].op && code[2].c == code[0].c && code[2].not == code[0].not && code[2].x == code[0].x && code[2].y == code[0].y && /* and not x y* */
             code[3].op == I_JUMP && code[3].x == 1 && code[4].op == I_MATCH;
}

/* Skip characters that no match can begin with. */
static size_t skip(const Regex *r, const char *s, size_t n, size_t at) {
    while (at < n && (unsigned char)s[at] < 128 && !is_in(r->starts, (unsigned char)s[at])) at++;
    return at;
}

/* Patterns such as [a-z]+ or \d+, which need no account of the ways to match. */
static bool find_run(const Regex *r, const char *s, size_t n, size_t from, int64_t at[2], void (*work)(void *, uint64_t), void *ctx) {
    bool inside = false;
    size_t i = from, begun = from;
    uint64_t steps = 0;
    for (;;) {
        if (!inside) {
            size_t next = skip(r, s, n, i);
            steps += next - i;
            i = next;
        }
        uint32_t c;
        int k = i < n ? utf8_decode((const unsigned char *)s + i, n - i, &c) : 0;
        bool taken = k && takes(r, &r->code.v[0], c);
        if (inside && !taken) break;
        if (i >= n) break;
        if (taken && !inside) inside = true, begun = i;
        i += (size_t)(k ? k : 1);
        if (++steps > 4096) work(ctx, steps / 16), steps = 0;
    }
    work(ctx, steps / 16 + 1);
    at[0] = (int64_t)begun;
    at[1] = (int64_t)i;
    return inside;
}

bool regex_find(Regex *r, const char *s, size_t n, size_t from, int64_t at[2 * REGEX_GROUPS], void (*work)(void *, uint64_t), void *ctx) {
    if (r->run) return find_run(r, s, n, from, at, work, ctx);
    size_t size = (size_t)r->code.n;
    int width = 2 * r->groups;
    /* It stays with the pattern, so that nothing is lost if `work` does not return. */
    if (!r->ints) {
        r->ints = xmalloc((10 * size + 4) * sizeof *r->ints);
        r->slots = xmalloc((2 * size * (size_t)width + 6 * size + 4 + (size_t)width) * sizeof *r->slots);
        memset(r->ints, 0, (10 * size + 4) * sizeof *r->ints);
    }
    int *ints = r->ints;
    Places now = {.dense = ints, .sparse = ints + size}, next = {.dense = ints + 2 * size, .sparse = ints + 3 * size};
    int64_t *slots = r->slots;
    now.slots = slots;
    next.slots = slots + size * (size_t)width;
    Run u = {.r = r, .s = s, .n = n, .at = from, .width = width, .stack = ints + 4 * size, .saved = slots + 2 * size * (size_t)width};
    int64_t *mine = u.saved + 6 * size + 4;
    bool found = false;
    /* A pattern that starts with a plain character can skip to it. */
    const Inst *first = &r->code.v[0];
    uint64_t steps = 0;
    for (;;) {
        if (!found && !now.n && first->op == I_CHAR && first->c < 128 && !r->fold) {
            const char *hit = u.at < n ? memchr(s + u.at, (int)first->c, n - u.at) : NULL;
            if (!hit) break;
            u.at = (size_t)(hit - s);
        } else if (!found && !now.n) {
            size_t place = skip(r, s, n, u.at);
            steps += place - u.at;
            u.at = place;
        }
        if (!found) {
            for (int i = 0; i < width; i++) mine[i] = -1;
            mine[0] = (int64_t)u.at;
            steps += follow(&u, &now, 0, mine);
        }
        if (!now.n) break;
        uint32_t c = 0;
        int k = u.at < n ? utf8_decode((const unsigned char *)s + u.at, n - u.at, &c) : 0;
        size_t here = u.at;
        u.at += (size_t)(k ? k : 1);
        for (int i = 0; i < now.n; i++) {
            const Inst *in = &r->code.v[now.dense[i]];
            int64_t *own = now.slots + (size_t)now.dense[i] * (size_t)width;
            if (in->op == I_MATCH) {
                memcpy(at, own, (size_t)width * sizeof *at);
                at[1] = (int64_t)here;
                found = true;
                break; /* what comes after is less preferred */
            }
            if (k && takes(r, in, c)) steps += follow(&u, &next, now.dense[i] + 1, own);
        }
        steps += (uint64_t)now.n;
        if (steps > 4096) work(ctx, steps / 16), steps = 0;
        if (!k) break;
        Places t = now;
        now = next;
        next = t;
        next.n = 0;
    }
    work(ctx, steps / 16 + 1);
    return found;
}
