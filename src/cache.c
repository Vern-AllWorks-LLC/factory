/* Factory: remembering which tests passed and which proofs succeeded.
 *
 * The cache is a text file of keys, one per line. Only successes are kept.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include "cache.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "os.h"
#include "query.h"

struct Cache {
    const char *path;
    const char **slots; /* interned keys, open addressing */
    size_t size, used;
};

static const char **find(Cache *c, const char *key) {
    size_t i = ((uintptr_t)key >> 4) * 2654435761u;
    while (c->slots[i % c->size] && c->slots[i % c->size] != key) i++;
    return &c->slots[i % c->size];
}

static void put(Cache *c, const char *key) {
    if (c->used * 2 >= c->size) {
        Cache old = *c;
        c->size = old.size ? old.size * 2 : 1024;
        c->slots = xmalloc(c->size * sizeof *c->slots);
        memset(c->slots, 0, c->size * sizeof *c->slots);
        for (size_t i = 0; i < old.size; i++)
            if (old.slots[i]) *find(c, old.slots[i]) = old.slots[i];
        free(old.slots);
    }
    const char **s = find(c, key);
    if (!*s) *s = key, c->used++;
}

Cache *cache_open(const char *dir) {
    if (!os_make_folder(dir)) return NULL;
    const char *path = arena_printf("%s/factory-cache.txt", dir);
    Buf text = {0};
    if (!os_append_line(path, "", 0) || !read_file(path, &text)) return NULL;
    Cache *c = xmalloc(sizeof *c);
    *c = (Cache){.path = path};
    /* Anything that is not a whole line of 64 characters is ignored. */
    for (size_t pos = 0; pos < text.len;) {
        const char *line = text.p + pos, *end = memchr(line, '\n', text.len - pos);
        if (!end) break;
        if (end - line == 64) put(c, intern(line, 64));
        pos += (size_t)(end - line) + 1;
    }
    buf_free(&text);
    return c;
}

void cache_close(Cache *c) {
    if (!c) return;
    free(c->slots);
    free(c);
}

void cache_key(Decl *d, const char *operation, char out[65]) {
    char closure[65];
    closure_hash(d, closure);
    const char *text = arena_printf("%s|%s|%s", FACTORY_VERSION, operation, closure);
    sha256_hex(text, strlen(text), out);
}

bool cache_has(Cache *c, const char *key) { return c && c->used && *find(c, intern(key, 64)); }

void cache_add(Cache *c, const char *key) {
    if (!c || cache_has(c, key)) return;
    put(c, intern(key, 64));
    /* One short append, so that runs sharing a cache do not mix lines. If it
     * fails, the work is merely done again next time. */
    os_append_line(c->path, arena_printf("%.64s\n", key), 65);
}
