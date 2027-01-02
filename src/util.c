/* Factory: shared utilities.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include "util.h"

#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "os.h"

static NORETURN void out_of_memory(void) {
    fputs("factory: out of memory\n", stderr);
    exit(70);
}

void *xmalloc(size_t n) {
    void *p = malloc(n ? n : 1);
    if (!p) out_of_memory();
    return p;
}

void *xrealloc(void *p, size_t n) {
    p = realloc(p, n ? n : 1);
    if (!p) out_of_memory();
    return p;
}

/* ---- buffers ---- */

static void buf_reserve(Buf *b, size_t extra) {
    if (extra > SIZE_MAX / 2 - b->len - 1) out_of_memory();
    size_t need = b->len + extra + 1;
    if (need <= b->cap) return;
    size_t cap = b->cap ? b->cap : 64;
    while (cap < need) cap *= 2;
    b->p = xrealloc(b->p, cap);
    b->cap = cap;
}

void buf_putn(Buf *b, const char *s, size_t n) {
    buf_reserve(b, n);
    if (n) memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = 0;
}

void buf_puts(Buf *b, const char *s) { buf_putn(b, s, strlen(s)); }
void buf_putc(Buf *b, char c) { buf_putn(b, &c, 1); }

static void buf_vprintf(Buf *b, const char *fmt, va_list ap) {
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap2);
    va_end(ap2);
    if (n < 0) return;
    buf_reserve(b, (size_t)n);
    vsnprintf(b->p + b->len, (size_t)n + 1, fmt, ap);
    b->len += (size_t)n;
}

void buf_printf(Buf *b, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    buf_vprintf(b, fmt, ap);
    va_end(ap);
}

void buf_indent(Buf *b, int n) {
    while (n-- > 0) buf_putn(b, "    ", 4);
}

void buf_free(Buf *b) {
    free(b->p);
    b->p = NULL;
    b->len = b->cap = 0;
}

const char *buf_str(Buf *b) {
    buf_reserve(b, 0);
    b->p[b->len] = 0;
    return b->p;
}

void json_str(Buf *b, const char *s, size_t n) {
    buf_putc(b, '"');
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
        case '"': buf_puts(b, "\\\""); break;
        case '\\': buf_puts(b, "\\\\"); break;
        case '\n': buf_puts(b, "\\n"); break;
        case '\r': buf_puts(b, "\\r"); break;
        case '\t': buf_puts(b, "\\t"); break;
        default:
            if (c < 0x20 || c == 0x7f) buf_printf(b, "\\u%04x", c);
            else buf_putc(b, (char)c);
        }
    }
    buf_putc(b, '"');
}

void json_cstr(Buf *b, const char *s) { json_str(b, s, strlen(s)); }

/* ---- arena ---- */

typedef struct Chunk {
    struct Chunk *next;
    size_t used, cap;
    max_align_t data[];
} Chunk;

typedef struct Interned {
    struct Interned *next;
    size_t n;
    const char *s;
} Interned;

#define INTERN_BUCKETS 4096

struct Heap {
    Heap *parent;
    Chunk *chunks;
    /* Parallel tasks share the heap of the call that started them. */
    pthread_mutex_t lock;
    /* Only in a root: */
    pthread_mutex_t tables;
    Interned **interned;
    void *data[HEAP_DATA_COUNT];
};

static Heap process_heap = {.lock = PTHREAD_MUTEX_INITIALIZER, .tables = PTHREAD_MUTEX_INITIALIZER};
static _Thread_local Heap *thread_heap;

Heap *heap_current(void) { return thread_heap ? thread_heap : &process_heap; }

Heap *heap_use(Heap *h) {
    Heap *before = heap_current();
    thread_heap = h;
    return before;
}

static Heap *heap_root(void) {
    Heap *h = heap_current();
    return h->parent ? h->parent : h;
}

Heap *heap_new(Heap *parent) {
    Heap *h = xmalloc(sizeof *h);
    memset(h, 0, sizeof *h);
    h->parent = parent;
    pthread_mutex_init(&h->lock, NULL);
    pthread_mutex_init(&h->tables, NULL);
    return h;
}

void heap_free(Heap *h) {
    for (Chunk *c = h->chunks, *next; c; c = next) {
        next = c->next;
        free(c);
    }
    pthread_mutex_destroy(&h->lock);
    pthread_mutex_destroy(&h->tables);
    free(h);
}

static void *heap_alloc(Heap *h, size_t n) {
    const size_t align = sizeof(max_align_t);
    n = (n + align - 1) / align * align;
    pthread_mutex_lock(&h->lock);
    if (!h->chunks || h->chunks->cap - h->chunks->used < n) {
        size_t cap = n > 65536 ? n : 65536;
        Chunk *c = xmalloc(sizeof *c + cap);
        c->next = h->chunks;
        c->used = 0;
        c->cap = cap;
        h->chunks = c;
    }
    void *p = (char *)h->chunks->data + h->chunks->used;
    h->chunks->used += n;
    pthread_mutex_unlock(&h->lock);
    memset(p, 0, n);
    return p;
}

void *arena(size_t n) { return heap_alloc(heap_current(), n); }
void *arena_root(size_t n) { return heap_alloc(heap_root(), n); }
void heap_lock(void) { pthread_mutex_lock(&heap_root()->tables); }
void heap_unlock(void) { pthread_mutex_unlock(&heap_root()->tables); }

void *heap_data(int which, size_t size) {
    Heap *h = heap_root();
    if (!h->data[which]) h->data[which] = heap_alloc(h, size);
    return h->data[which];
}

char *arena_strn(const char *s, size_t n) {
    char *p = arena(n + 1);
    if (n) memcpy(p, s, n);
    return p;
}

char *arena_printf(const char *fmt, ...) {
    Buf b = {0};
    va_list ap;
    va_start(ap, fmt);
    buf_vprintf(&b, fmt, ap);
    va_end(ap);
    char *s = arena_strn(buf_str(&b), b.len);
    buf_free(&b);
    return s;
}

const char *intern(const char *s, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) h = (h ^ (unsigned char)s[i]) * 16777619u;
    Heap *root = heap_root();
    pthread_mutex_lock(&root->tables);
    if (!root->interned) root->interned = heap_alloc(root, INTERN_BUCKETS * sizeof *root->interned);
    Interned **slot = &root->interned[h % INTERN_BUCKETS], *e = *slot;
    while (e && !(e->n == n && memcmp(e->s, s, n) == 0)) e = e->next;
    if (!e) {
        e = heap_alloc(root, sizeof *e);
        char *text = heap_alloc(root, n + 1);
        if (n) memcpy(text, s, n);
        e->n = n;
        e->s = text;
        e->next = *slot;
        *slot = e;
    }
    pthread_mutex_unlock(&root->tables);
    return e->s;
}

const char *interns(const char *s) { return intern(s, strlen(s)); }

/* ---- SHA-256 (FIPS 180-4) ---- */

static const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

static uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

static void sha256_block(uint32_t h[8], const unsigned char *p) {
    uint32_t w[64], v[8];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 |
               (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    memcpy(v, h, sizeof v);
    for (int i = 0; i < 64; i++) {
        uint32_t s1 = rotr(v[4], 6) ^ rotr(v[4], 11) ^ rotr(v[4], 25);
        uint32_t ch = (v[4] & v[5]) ^ (~v[4] & v[6]);
        uint32_t t1 = v[7] + s1 + ch + K[i] + w[i];
        uint32_t s0 = rotr(v[0], 2) ^ rotr(v[0], 13) ^ rotr(v[0], 22);
        uint32_t t2 = s0 + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
        for (int j = 7; j > 0; j--) v[j] = v[j - 1];
        v[4] += t1;
        v[0] = t1 + t2;
    }
    for (int i = 0; i < 8; i++) h[i] += v[i];
}

void sha256_hex(const void *data, size_t n, char out[65]) {
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                     0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    const unsigned char *p = data;
    size_t left = n;
    for (; left >= 64; left -= 64, p += 64) sha256_block(h, p);
    unsigned char tail[128] = {0};
    if (left) memcpy(tail, p, left);
    tail[left] = 0x80;
    size_t total = left + 9 <= 64 ? 64 : 128;
    uint64_t bits = (uint64_t)n * 8;
    for (int i = 0; i < 8; i++) tail[total - 1 - (size_t)i] = (unsigned char)(bits >> (8 * i));
    sha256_block(h, tail);
    if (total == 128) sha256_block(h, tail + 64);
    for (int i = 0; i < 8; i++) snprintf(out + i * 8, 9, "%08x", (unsigned)h[i]);
}

/* ---- UTF-8 ---- */

int utf8_decode(const unsigned char *s, size_t n, uint32_t *cp) {
    if (n == 0) return 0;
    if (s[0] < 0x80) return *cp = s[0], 1;
    int len = s[0] >= 0xf0 ? 4 : s[0] >= 0xe0 ? 3 : 2;
    if (s[0] < 0xc2 || s[0] > 0xf4 || n < (size_t)len) return 0;
    uint32_t c = s[0] & (0x7fu >> len);
    for (int i = 1; i < len; i++) {
        if ((s[i] & 0xc0) != 0x80) return 0;
        c = c << 6 | (s[i] & 0x3f);
    }
    if ((len == 3 && c < 0x800) || (len == 4 && c < 0x10000) || c > 0x10ffff ||
        (c >= 0xd800 && c <= 0xdfff))
        return 0;
    *cp = c;
    return len;
}

int utf8_encode(uint32_t c, char out[4]) {
    if (c < 0x80) return out[0] = (char)c, 1;
    if (c < 0x800) {
        out[0] = (char)(0xc0 | c >> 6);
        out[1] = (char)(0x80 | (c & 0x3f));
        return 2;
    }
    if (c >= 0xd800 && c <= 0xdfff) return 0;
    if (c < 0x10000) {
        out[0] = (char)(0xe0 | c >> 12);
        out[1] = (char)(0x80 | (c >> 6 & 0x3f));
        out[2] = (char)(0x80 | (c & 0x3f));
        return 3;
    }
    if (c > 0x10ffff) return 0;
    out[0] = (char)(0xf0 | c >> 18);
    out[1] = (char)(0x80 | (c >> 12 & 0x3f));
    out[2] = (char)(0x80 | (c >> 6 & 0x3f));
    out[3] = (char)(0x80 | (c & 0x3f));
    return 4;
}

int64_t utf8_count(const char *s, size_t n) {
    int64_t count = 0;
    uint32_t cp;
    for (size_t i = 0; i < n; count++) {
        /* Most text is ASCII, where eight bytes can be looked at together. */
        for (uint64_t eight; n - i >= 8; i += 8, count += 8) {
            memcpy(&eight, s + i, 8);
            if (eight & 0x8080808080808080u) break;
        }
        if (i == n) break;
        int k = utf8_decode((const unsigned char *)s + i, n - i, &cp);
        if (!k) return -1;
        i += (size_t)k;
    }
    return count;
}

/* ---- base64 (RFC 4648) ---- */

static const char base64_digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

void base64_encode(Buf *b, const char *s, size_t n) {
    const unsigned char *p = (const unsigned char *)s;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)p[i] << 16 | (i + 1 < n ? (uint32_t)p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);
        char out[4] = {base64_digits[v >> 18], base64_digits[v >> 12 & 63], i + 1 < n ? base64_digits[v >> 6 & 63] : '=',
                       i + 2 < n ? base64_digits[v & 63] : '='};
        buf_putn(b, out, 4);
    }
}

bool base64_decode(Buf *b, const char *s, size_t n) {
    if (n % 4) return false;
    for (size_t i = 0; i < n; i += 4) {
        uint32_t v = 0;
        int pad = 0;
        for (int j = 0; j < 4; j++) {
            char c = s[i + (size_t)j];
            const char *d = c ? strchr(base64_digits, c) : NULL;
            if (c == '=' && i + 4 == n && j >= 2) pad++;
            else if (!d || pad) return false;
            v = v << 6 | (d ? (uint32_t)(d - base64_digits) : 0);
        }
        /* Bits that would be dropped must be zero, so each value has one spelling. */
        if ((pad == 1 && (v & 0xff)) || (pad == 2 && (v & 0xffff))) return false;
        char out[3] = {(char)(v >> 16), (char)(v >> 8), (char)v};
        buf_putn(b, out, (size_t)(3 - pad));
    }
    return true;
}

/* ---- files ---- */

bool read_file(const char *path, Buf *out) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    char tmp[65536];
    size_t n;
    while ((n = fread(tmp, 1, sizeof tmp, f)) > 0) buf_putn(out, tmp, n);
    int err = ferror(f) ? (errno ? errno : EIO) : 0;
    fclose(f);
    errno = err;
    return err == 0;
}

bool write_file_atomic(const char *path, const char *data, size_t n) {
    uint64_t r = 0;
    os_random(&r, sizeof r);
    char *tmp = arena_printf("%s.tmp-%016llx", path, (unsigned long long)r);
    FILE *f = os_create_private(tmp); /* a file that is replaced passes on its permissions */
    if (!f) return false;
    bool ok = fwrite(data, 1, n, f) == n;
    ok = fclose(f) == 0 && ok;
    ok = ok && os_replace(tmp, path);
    int err = errno;
    if (!ok) os_remove_file(tmp);
    errno = err;
    return ok;
}

/* ---- numbers and text ---- */

void format_float(Buf *b, double d) {
    char s[64];
    for (int prec = 15; prec <= 17; prec++) {
        snprintf(s, sizeof s, "%.*g", prec, d);
        if (strtod(s, NULL) == d) break;
    }
    if (!strpbrk(s, ".")) {
        /* Factory float literals always carry a decimal point. */
        char *e = strpbrk(s, "e");
        if (e) buf_printf(b, "%.*s.0%s", (int)(e - s), s, e);
        else buf_printf(b, "%s.0", s);
        return;
    }
    buf_puts(b, s);
}

int edit_distance(const char *a, const char *b) {
    size_t n = strlen(a), m = strlen(b);
    if (n > 63 || m > 63) return 99;
    int row[64];
    for (size_t j = 0; j <= m; j++) row[j] = (int)j;
    for (size_t i = 1; i <= n; i++) {
        int diag = row[0];
        row[0] = (int)i;
        for (size_t j = 1; j <= m; j++) {
            int best = diag + (a[i - 1] != b[j - 1]);
            if (row[j] + 1 < best) best = row[j] + 1;
            if (row[j - 1] + 1 < best) best = row[j - 1] + 1;
            diag = row[j];
            row[j] = best;
        }
    }
    return row[m];
}

bool add_i64(int64_t a, int64_t b, int64_t *r) {
    if ((b > 0 && a > INT64_MAX - b) || (b < 0 && a < INT64_MIN - b)) return false;
    *r = a + b;
    return true;
}

bool sub_i64(int64_t a, int64_t b, int64_t *r) {
    if ((b < 0 && a > INT64_MAX + b) || (b > 0 && a < INT64_MIN + b)) return false;
    *r = a - b;
    return true;
}

bool mul_i64(int64_t a, int64_t b, int64_t *r) {
    if (a > 0 ? (b > 0 ? a > INT64_MAX / b : b < INT64_MIN / a)
              : (b > 0 ? a < INT64_MIN / b : (a != 0 && b < INT64_MAX / a)))
        return false;
    *r = a * b;
    return true;
}
