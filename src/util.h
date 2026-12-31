/* Factory: shared utilities (memory, buffers, hashing, UTF-8, files).
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_UTIL_H
#define FACTORY_UTIL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#define PRINTF_LIKE(a, b) __attribute__((format(printf, a, b)))
#define NORETURN __attribute__((noreturn))
#else
#define PRINTF_LIKE(a, b)
#define NORETURN
#endif

/* Growable byte buffer. The contents are always NUL-terminated once written. */
typedef struct {
    char *p;
    size_t len, cap;
} Buf;

void buf_putn(Buf *b, const char *s, size_t n);
void buf_puts(Buf *b, const char *s);
void buf_putc(Buf *b, char c);
void buf_printf(Buf *b, const char *fmt, ...) PRINTF_LIKE(2, 3);
void buf_indent(Buf *b, int n);
void buf_free(Buf *b);
const char *buf_str(Buf *b);

/* Append a JSON string literal, including the quotes. */
void json_str(Buf *b, const char *s, size_t n);
void json_cstr(Buf *b, const char *s);

/* Allocation that aborts on exhaustion. */
void *xmalloc(size_t n);
void *xrealloc(void *p, size_t n);

/* Process-lifetime arena; memory is zeroed. */
void *arena(size_t n);
char *arena_strn(const char *s, size_t n);
char *arena_printf(const char *fmt, ...) PRINTF_LIKE(1, 2);
/* Interned strings may be compared by pointer. */
const char *intern(const char *s, size_t n);
const char *interns(const char *s);

/* Typed growable vector. */
#define VEC(T)     \
    struct {       \
        T *v;      \
        int n, cap; \
    }
#define vec_push(vec, item)                                                    \
    do {                                                                       \
        if ((vec).n == (vec).cap) {                                            \
            (vec).cap = (vec).cap ? (vec).cap * 2 : 8;                         \
            (vec).v = xrealloc((vec).v, (size_t)(vec).cap * sizeof *(vec).v);  \
        }                                                                      \
        (vec).v[(vec).n++] = (item);                                           \
    } while (0)

/* SHA-256 as 64 lowercase hex digits plus NUL. */
void sha256_hex(const void *data, size_t n, char out[65]);

/* Decode one code point; returns its byte length, or 0 if malformed. */
int utf8_decode(const unsigned char *s, size_t n, uint32_t *cp);
int utf8_encode(uint32_t cp, char out[4]);
/* Number of code points, or -1 if the bytes are not valid UTF-8. */
int64_t utf8_count(const char *s, size_t n);

void base64_encode(Buf *b, const char *s, size_t n);
/* Strict: whole groups, with padding. */
bool base64_decode(Buf *b, const char *s, size_t n);

int64_t monotonic_ms(void);

/* Whole-file helpers. On failure they return false and leave errno set. */
bool read_file(const char *path, Buf *out);
bool write_file_atomic(const char *path, const char *data, size_t n);

/* Shortest decimal text that reads back as the same double. */
void format_float(Buf *b, double d);

int edit_distance(const char *a, const char *b);

/* Checked arithmetic: return false on overflow. */
bool add_i64(int64_t a, int64_t b, int64_t *r);
bool sub_i64(int64_t a, int64_t b, int64_t *r);
bool mul_i64(int64_t a, int64_t b, int64_t *r);

#endif
