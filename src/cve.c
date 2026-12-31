/* Factory: the advanced scan, which asks cve.org about the software that a
 * program uses.
 *
 * What is sent is the names of programs and libraries, and nothing about the
 * code. cve.org can filter by version, but few records carry what that needs,
 * so this searches by name and reads the version ranges in each record itself.
 * Answers are kept for a day, as cve.org asks of its users.
 * https://cveproject.github.io/search-api-responsible-use
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "builtins.h"
#include "json.h"
#include "net.h"
#include "os.h"
#include "query.h"
#include "secure.h"

#ifdef __GLIBC__
#include <gnu/libc-version.h>
#endif

#define SEARCH_URL "https://search.cve.org/search"
#define USER_AGENT "factory/" FACTORY_VERSION " (https://github.com/Vern-AllWorks-LLC/factory)"
#define KEEP_MS ((int64_t)24 * 3600 * 1000)
#define PAGE 500
#define MAX_PAGES 8

/* Software that cve.org knows under these names. */
typedef struct {
    const char *name;     /* what the program or the library calls itself */
    const char *products; /* names in the records, separated by | */
    const char *search;   /* words to search for, separated by | */
} Known;

static const Known known[] = {
    /* what a connection is made of, as libcurl lists it */
    {"libcurl", "curl|libcurl", "curl|libcurl"}, {"OpenSSL", "openssl", "openssl"}, {"LibreSSL", "libressl", "libressl"},
    {"GnuTLS", "gnutls", "gnutls"}, {"wolfSSL", "wolfssl", "wolfssl"}, {"mbedTLS", "mbed tls|mbedtls|mbed_tls", "mbed"},
    {"zlib", "zlib", "zlib"}, {"brotli", "brotli", "brotli"}, {"zstd", "zstandard|zstd", "zstandard|zstd"},
    {"nghttp2", "nghttp2", "nghttp2"}, {"ngtcp2", "ngtcp2", "ngtcp2"}, {"nghttp3", "nghttp3", "nghttp3"},
    {"libssh2", "libssh2", "libssh2"}, {"libssh", "libssh", "libssh"}, {"c-ares", "c-ares", "c-ares"},
    {"libidn2", "libidn2", "libidn2"}, {"OpenLDAP", "openldap", "openldap"},
    /* what a native program is made with */
    {"glibc", "glibc|gnu c library|the gnu c library", "glibc|gnu c library"},
    /* programs that process.run may start; each answers to --version */
    {"curl", "curl", "curl|libcurl"}, {"wget", "wget", "wget"}, {"git", "git", "git"}, {"bash", "bash", "bash"},
    {"ssh", "openssh", "openssh"}, {"python3", "python|cpython", "python|cpython"}, {"node", "node|node.js", "node.js"},
    {"perl", "perl", "perl"}, {"php", "php", "php"}, {"ruby", "ruby", "ruby"}, {"java", "openjdk|java se", "java se|openjdk"},
    {"ffmpeg", "ffmpeg", "ffmpeg"}, {"magick", "imagemagick", "imagemagick"}, {"convert", "imagemagick", "imagemagick"},
    {"gs", "ghostscript", "ghostscript"}, {"tar", "tar", "gnu tar"}, {"gzip", "gzip", "gzip"}, {"unzip", "unzip", "unzip"},
    {"jq", "jq", "jq"}, {"sqlite3", "sqlite", "sqlite"}, {"psql", "postgresql", "postgresql"}, {"docker", "docker|moby|docker engine", "docker|moby"},
    {"kubectl", "kubernetes|kubectl", "kubernetes"}, {"gpg", "gnupg", "gnupg"}, {"openssl", "openssl", "openssl"}, {"rsync", "rsync", "rsync"},
    {"gcc", "gcc", "gcc"}, {"sudo", "sudo", "sudo"}, {"vim", "vim", "vim"}, {"exiftool", "exiftool", "exiftool"},
};

/* ---- versions ---- */

/* The next part of a version: how it ranks, and its value. */
static int version_part(const char **s, long *number, char word[16]) {
    while (**s && !((**s >= '0' && **s <= '9') || ((**s | 32) >= 'a' && (**s | 32) <= 'z'))) (*s)++;
    *number = 0;
    word[0] = 0;
    if (!**s) return 2; /* a part that is not there counts as 0 */
    if (**s >= '0' && **s <= '9') {
        *number = strtol(*s, (char **)s, 10);
        return 2;
    }
    int n = 0;
    for (; (**s | 32) >= 'a' && (**s | 32) <= 'z'; (*s)++)
        if (n < 15) word[n++] = (char)(**s | 32);
    word[n] = 0;
    static const char *const before[] = {"alpha", "beta", "rc", "pre", "dev"};
    for (int i = 0; i < 5; i++)
        if (strcmp(word, before[i]) == 0) return 0; /* 3.0-beta comes before 3.0 */
    return 3;                                       /* 1.1.1a comes after 1.1.1 */
}

static int compare_versions(const char *a, const char *b) {
    if ((*a | 32) == 'v') a++;
    if ((*b | 32) == 'v') b++;
    while (*a || *b) {
        long x, y;
        char v[16], w[16];
        int i = version_part(&a, &x, v), j = version_part(&b, &y, w);
        if (i != j) return i < j ? -1 : 1;
        if (x != y) return x < y ? -1 : 1;
        int k = strcmp(v, w);
        if (k) return k < 0 ? -1 : 1;
    }
    return 0;
}

static bool plain_version(const char *s) {
    if ((*s | 32) == 'v') s++;
    size_t digits = strspn(s, "0123456789");
    /* Seven characters and no dot is a commit. */
    return digits > 0 && !strpbrk(s, " <>=,*") && (strchr(s, '.') || s[digits] == 0 || strlen(s) < 7);
}

/* ---- records ---- */

typedef struct {
    const char *s;
    size_t n;
} Raw;

static bool member(Raw o, const char *key, Raw *out) { return json_member(o.s, o.n, key, &out->s, &out->n); }

static const char *text_of(Raw o, const char *key) {
    Raw v;
    Buf b = {0};
    const char *s = member(o, key, &v) && json_text(v.s, v.n, &b) ? arena_strn(buf_str(&b), b.len) : NULL;
    buf_free(&b);
    return s;
}

static bool in_list(const char *list, const char *word) { /* a|b|c, ignoring case */
    size_t n = strlen(word);
    for (const char *p = list; *p;) {
        size_t k = strcspn(p, "|"), i = 0;
        while (i < k && i < n && (p[i] | 32) == (word[i] | 32)) i++;
        if (i == k && i == n) return true;
        p += k + (p[k] == '|');
    }
    return false;
}

typedef struct {
    const char *id, *title, *severity;
    const char *fixed, *last; /* the version with the repair, or else the last one without */
    double score;
    bool exploited;
} Cve;

typedef struct {
    const Known *known;
    const char *name, *version;
    Module *m;
    int start, end;
    VEC(Cve) cves;
    const char *failed;
} Component;

typedef struct {
    Component *c;
    Cve *cve;
    bool yes, no;
    const char *newest; /* of versions that are listed one by one */
    bool listed;        /* and whether this one is among them */
} Judge;

/* One range of an "affected" entry. */
static bool judge_range(void *ctx, const char *k, size_t kn, const char *v, size_t vn) {
    Judge *j = ctx;
    Raw e = {v, vn};
    (void)k, (void)kn;
    const char *at = j->c->version, *from = text_of(e, "version"), *below = text_of(e, "lessThan"), *to = text_of(e, "lessThanOrEqual"),
               *status = text_of(e, "status");
    if (!from || !status) return true;
    const char *end = below ? below : to, *type = text_of(e, "versionType");
    if (type && strcmp(type, "git") == 0) return true; /* commits have no order that can be seen here */
    bool open = end && strcmp(end, "*") == 0, exact = plain_version(from), hit;
    if (!exact && !end && strcmp(from, "*") != 0) return true; /* words, not versions */
    if (end && !open && !plain_version(end)) return true;
    /* Some records write "before 8.4" as the range from 8.4 to 8.4. */
    if (!exact || (below && !open && compare_versions(from, below) >= 0)) from = "0";
    if (end) hit = compare_versions(at, from) >= 0 && (open || (below ? compare_versions(at, below) < 0 : compare_versions(at, to) <= 0));
    else hit = compare_versions(at, from) == 0 || !exact;
    bool single = exact && (!end || (to && !open && compare_versions(from, to) == 0));
    if (single && strcmp(status, "affected") == 0) {
        if (!j->newest || compare_versions(from, j->newest) > 0) j->newest = from;
        j->listed |= hit;
    }
    if (hit && strcmp(status, "affected") == 0) {
        j->yes = true;
        if (below && !open) j->cve->fixed = below;
        if (to && !open) j->cve->last = to;
    }
    if (hit && strcmp(status, "unaffected") == 0) j->no = true;
    return true;
}

static bool judge_affected(void *ctx, const char *k, size_t kn, const char *v, size_t vn) {
    Judge *j = ctx;
    Raw a = {v, vn}, versions;
    (void)k, (void)kn;
    const char *product = text_of(a, "product"), *otherwise = text_of(a, "defaultStatus");
    if (!product || !in_list(j->c->known->products, product) || !member(a, "versions", &versions)) return true;
    Judge one = {.c = j->c, .cve = j->cve};
    json_each(versions.s, versions.n, judge_range, &one);
    if (otherwise && strcmp(otherwise, "affected") == 0 && !one.no) one.yes = true;
    if (one.listed) j->cve->last = one.newest;
    j->yes |= one.yes && !one.no;
    return true;
}

/* Metrics name their scale in the key: cvssV3_1, cvssV4_0 and so on. */
static bool read_scale(void *ctx, const char *k, size_t kn, const char *v, size_t vn) {
    Cve *c = ctx;
    Raw m = {v, vn}, score;
    if (kn > 6 && memcmp(k, "\"cvssV", 6) == 0 && member(m, "baseScore", &score)) {
        double x = strtod(arena_strn(score.s, score.n), NULL);
        const char *severity = text_of(m, "baseSeverity");
        if (x > c->score && severity) c->score = x, c->severity = severity;
    }
    const char *type = kn == 7 && memcmp(k, "\"other\"", 7) == 0 ? text_of(m, "type") : NULL;
    if (type && strcmp(type, "kev") == 0) c->exploited = true;
    return true;
}

static bool read_metric(void *ctx, const char *k, size_t kn, const char *v, size_t vn) {
    (void)k, (void)kn;
    json_each(v, vn, read_scale, ctx);
    return true;
}

static bool read_container(void *ctx, const char *k, size_t kn, const char *v, size_t vn) {
    Judge *j = ctx;
    Raw c = {v, vn}, part, first;
    (void)k, (void)kn;
    if (member(c, "affected", &part)) json_each(part.s, part.n, judge_affected, j);
    if (member(c, "metrics", &part)) json_each(part.s, part.n, read_metric, j->cve);
    if (!j->cve->title) j->cve->title = text_of(c, "title");
    if (member(c, "descriptions", &part) && json_item(part.s, part.n, 0, &first.s, &first.n)) {
        const char *d = text_of(first, "value");
        if (!j->cve->title || !*j->cve->title || strncmp(j->cve->title, "CVE ", 4) == 0 || strncmp(j->cve->title, "CISA ", 5) == 0) j->cve->title = d;
    }
    return true;
}

static bool read_record(void *ctx, const char *k, size_t kn, const char *v, size_t vn) {
    Component *c = ctx;
    Raw r = {v, vn}, inner, meta, containers, part;
    (void)k, (void)kn;
    if (member(r, "cve", &inner)) r = inner;
    if (!member(r, "cveMetadata", &meta) || !member(r, "containers", &containers)) return true;
    Cve cve = {.id = text_of(meta, "cveId")};
    if (!cve.id || strncmp(cve.id, "CVE-", 4) != 0) return true;
    for (int i = 0; i < c->cves.n; i++)
        if (strcmp(c->cves.v[i].id, cve.id) == 0) return true;
    Judge j = {.c = c, .cve = &cve};
    if (member(containers, "cna", &part)) read_container(&j, NULL, 0, part.s, part.n);
    if (member(containers, "adp", &part)) json_each(part.s, part.n, read_container, &j);
    if (!j.yes) return true;
    if (!cve.title) cve.title = "";
    /* One line, and not an essay. */
    char *t = arena_strn(cve.title, strlen(cve.title));
    size_t n = strcspn(t, "\r\n");
    if (n > 140)
        for (n = 140; n > 0 && ((unsigned char)t[n] & 0xc0) == 0x80;) n--;
    t[n] = 0;
    cve.title = t;
    keep_push(c->cves, cve);
    return true;
}

/* ---- asking ---- */

static bool never(void *ctx) { return (void)ctx, false; }

/* Returns an error message, or NULL with the answer in `out`. */
static const char *ask(const char *body, Buf *out) {
    Header headers[] = {{"Content-Type", "application/json"}, {"Accept", "application/json"}, {"User-Agent", USER_AGENT}};
    for (int attempt = 0;; attempt++) {
        HttpCall c = {.method = "POST", .url = SEARCH_URL, .headers = headers, .nheaders = 3, .body = body, .body_len = strlen(body),
                      .timeout_ms = 40000, .cancelled = never};
        HttpReply r = {0};
        const char *err = http_send(&c, &r);
        long status = r.status;
        free(r.headers.v);
        if (!err && status == 200 && json_valid(buf_str(&r.body), r.body.len)) return *out = r.body, NULL;
        buf_free(&r.body);
        /* Told to slow down: wait, twice at most. */
        bool busy = !err && (status == 429 || status == 503);
        if (!busy || attempt == 2) return err ? err : arena_printf("cve.org answered with status %ld", status);
        os_sleep_ms(3000 << attempt);
    }
}

static const char *cache_path(const char *key) {
    const char *base = getenv("XDG_CACHE_HOME"), *under = "";
#ifdef _WIN32
    base = getenv("LOCALAPPDATA");
#else
    if (!base || !*base) base = getenv("HOME"), under = "/.cache";
#endif
    char hash[65];
    if (!base || !*base) return NULL;
    const char *dir = arena_printf("%s%s", base, under);
    if (!os_make_folder(dir)) return NULL;
    dir = arena_printf("%s/factory", dir);
    if (!os_make_folder(dir)) return NULL;
    sha256_hex(key, strlen(key), hash);
    return arena_printf("%s/cve-%.24s.json", dir, hash);
}

/* An answer from the last day, if it was kept. */
static bool recall(const char *path, Raw *cves) {
    Buf *b = arena(sizeof *b);
    Raw all, time;
    if (!path || !read_file(path, b) || !json_valid(buf_str(b), b->len)) return false;
    all = (Raw){b->p, b->len};
    if (!member(all, "time", &time) || !member(all, "cves", cves)) return false;
    int64_t age = os_now_ms() - strtoll(arena_strn(time.s, time.n), NULL, 10);
    return age >= 0 && age < KEEP_MS;
}

static bool recall_cve(void *ctx, const char *k, size_t kn, const char *v, size_t vn) {
    Component *c = ctx;
    Raw r = {v, vn}, score;
    (void)k, (void)kn;
    Cve cve = {.id = text_of(r, "id"), .title = text_of(r, "title"), .severity = text_of(r, "severity"), .fixed = text_of(r, "fixed_in"),
               .last = text_of(r, "last_affected")};
    if (member(r, "score", &score)) cve.score = strtod(arena_strn(score.s, score.n), NULL);
    cve.exploited = member(r, "exploited", &score);
    if (cve.id) keep_push(c->cves, cve);
    return true;
}

static void put_cves(Buf *b, Component *c) {
    buf_putc(b, '[');
    for (int i = 0; i < c->cves.n; i++) {
        Cve *v = &c->cves.v[i];
        buf_puts(b, i ? ",{\"id\":" : "{\"id\":");
        json_cstr(b, v->id);
        buf_puts(b, ",\"title\":");
        json_cstr(b, v->title ? v->title : "");
        if (v->severity) {
            buf_puts(b, ",\"severity\":");
            json_cstr(b, v->severity);
            buf_printf(b, ",\"score\":%.1f", v->score);
        }
        if (v->fixed) {
            buf_puts(b, ",\"fixed_in\":");
            json_cstr(b, v->fixed);
        } else if (v->last) {
            buf_puts(b, ",\"last_affected\":");
            json_cstr(b, v->last);
        }
        if (v->exploited) buf_puts(b, ",\"exploited\":true");
        buf_puts(b, ",\"url\":");
        json_cstr(b, arena_printf("https://www.cve.org/CVERecord?id=%s", v->id));
        buf_putc(b, '}');
    }
    buf_putc(b, ']');
}

static int by_score(const void *a, const void *b) {
    const Cve *x = a, *y = b;
    if (x->exploited != y->exploited) return y->exploited - x->exploited;
    return x->score != y->score ? (x->score < y->score ? 1 : -1) : strcmp(y->id, x->id);
}

static void look_up(Component *c) {
    const char *path = cache_path(arena_printf("3|%s|%s", c->known->name, c->version));
    Raw kept;
    if (recall(path, &kept)) {
        json_each(kept.s, kept.n, recall_cve, c);
        return;
    }
    for (const char *w = c->known->search; *w && !c->failed;) {
        size_t n = strcspn(w, "|");
        for (int page = 1; page <= MAX_PAGES; page++) {
            Buf q = {0}, answer = {0};
            Raw all, records, pages, total;
            buf_puts(&q, "{\"keywordSearch\":");
            json_str(&q, w, n);
            buf_printf(&q, ",\"noRejected\":true,\"resultsPerPage\":%d,\"pageNumber\":%d,\"sort\":{\"property\":\"datePublished\",\"order\":\"desc\"}}", PAGE, page);
            c->failed = ask(buf_str(&q), &answer);
            buf_free(&q);
            if (c->failed) break;
            all = (Raw){answer.p, answer.len};
            if (!member(all, "records", &records) || !member(all, "pagination", &pages) || !member(pages, "totalResults", &total)) {
                c->failed = "cve.org gave an answer in a form that is not known here";
                buf_free(&answer);
                break;
            }
            json_each(records.s, records.n, read_record, c);
            long count = strtol(arena_strn(total.s, total.n), NULL, 10);
            buf_free(&answer);
            if (count <= (long)page * PAGE) break;
        }
        w += n + (w[n] == '|');
    }
    if (c->cves.n > 1) qsort(c->cves.v, (size_t)c->cves.n, sizeof *c->cves.v, by_score);
    if (c->failed || !path) return;
    Buf b = {0};
    buf_printf(&b, "{\"time\":%lld,\"cves\":", (long long)os_now_ms());
    put_cves(&b, c);
    buf_puts(&b, "}\n");
    write_file_atomic(path, buf_str(&b), b.len);
    buf_free(&b);
}

/* ---- what the program uses ---- */

typedef struct {
    Program *p;
    Module *m;
    VEC(Component) parts;
    Buf unknown; /* JSON list of programs that nothing is known about */
    bool net;
} Inventory;

static const Known *find_known(const char *name) {
    for (size_t i = 0; i < sizeof known / sizeof *known; i++)
        if (strcmp(known[i].name, name) == 0) return &known[i];
    return NULL;
}

/* The first thing in a text that looks like a version. */
static const char *version_in(const char *s) {
    for (; *s; s++) {
        if (*s < '0' || *s > '9') continue;
        size_t n = strspn(s, "0123456789."), digits = strcspn(s, ".");
        if (digits < n && n - digits > 1) {
            if (s[n - 1] == '.') n--;
            else while ((s[n] >= 'a' && s[n] <= 'z') || (s[n] >= '0' && s[n] <= '9')) n++; /* 1.1.1w, 9.6p1 */
            return arena_strn(s, n);
        }
        s += n - 1;
    }
    return NULL;
}

static void add_component(Inventory *v, const Known *k, const char *version, int start, int end) {
    for (int i = 0; i < v->parts.n; i++)
        if (v->parts.v[i].known == k) return;
    Component c = {.known = k, .name = k->name, .version = version, .m = v->m, .start = start, .end = end};
    keep_push(v->parts, c);
}

/* Only programs from the table are ever started, and only to ask their version. */
static void add_program(Inventory *v, Expr *e) {
    const char *base = e->text;
    for (const char *c = e->text; *c; c++)
        if (*c == '/' || *c == '\\') base = c + 1;
    const Known *k = find_known(base);
    if (k) {
        char *argv[] = {arena_printf("%s", base), arena_printf("%s", strcmp(base, "ssh") == 0 ? "-V" : strcmp(base, "java") == 0 || strcmp(base, "ffmpeg") == 0 ? "-version" : "--version"), NULL};
        OsCommand c = {.argv = argv, .input = "", .timeout_ms = 5000, .max_output = 1 << 20};
        OsResult r = {0};
        const char *version = os_run(&c, &r) == NULL ? version_in(buf_str(r.out.len ? &r.out : &r.err)) : NULL;
        buf_free(&r.out);
        buf_free(&r.err);
        if (version) {
            add_component(v, k, version, e->start, e->end);
            return;
        }
    }
    Buf name = {0};
    json_cstr(&name, e->text);
    if (!strstr(buf_str(&v->unknown), buf_str(&name))) buf_printf(&v->unknown, "%s%s", v->unknown.len ? "," : "", buf_str(&name));
    buf_free(&name);
}

static void take_stock(void *ctx, Node *n) {
    Inventory *v = ctx;
    if (!n->e || n->e->kind != E_CALL || !n->e->builtin) return;
    int id = n->e->builtin->id;
    if (id == B_PROCESS_RUN && n->e->args[1]->kind == E_LIST && n->e->args[1]->nargs && n->e->args[1]->args[0]->kind == E_TEXT)
        add_program(v, n->e->args[1]->args[0]);
    if ((id == B_NET_REQUEST || id == B_NET_STREAM || id == B_NET_UPLOAD) && !v->net) {
        v->net = true;
        /* libcurl/8.12.1 OpenSSL/3.5.5 zlib/1.3.1 ... */
        for (const char *s = http_library(); *s;) {
            size_t len = strcspn(s, " "), name = strcspn(s, "/");
            if (name < len) {
                const Known *k = find_known(arena_strn(s, name));
                const char *version = k ? version_in(arena_strn(s + name + 1, len - name - 1)) : NULL;
                if (version) add_component(v, k, version, n->start, n->end);
            }
            s += len;
            while (*s == ' ') s++;
        }
    }
}

/* ---- the scan ---- */

/* Exploited flaws of the same kind in other software, to show what is at stake. */
static const char *precedents(int cwe, const char **failed) {
    const char *path = cache_path(arena_printf("cwe|%d", cwe));
    Buf answer = {0}, b = {0};
    Raw kept, all, records, item, meta;
    if (recall(path, &kept)) return arena_strn(kept.s, kept.n);
    *failed = ask(arena_printf("{\"cweIds\":\"CWE-%d\",\"knownExploited\":true,\"noRejected\":true,\"resultsPerPage\":3,"
                               "\"sort\":{\"property\":\"datePublished\",\"order\":\"desc\"}}", cwe), &answer);
    buf_putc(&b, '[');
    if (!*failed) {
        all = (Raw){answer.p, answer.len};
        for (int i = 0; member(all, "records", &records) && json_item(records.s, records.n, i, &item.s, &item.n); i++) {
            Raw inner;
            if (member(item, "cve", &inner)) item = inner;
            const char *id = member(item, "cveMetadata", &meta) ? text_of(meta, "cveId") : NULL;
            if (!id) continue;
            if (b.len > 1) buf_putc(&b, ',');
            json_cstr(&b, id);
        }
    }
    buf_putc(&b, ']');
    const char *list = arena_strn(buf_str(&b), b.len);
    if (!*failed && path) {
        const char *text = arena_printf("{\"time\":%lld,\"cves\":%s}\n", (long long)os_now_ms(), list);
        write_file_atomic(path, text, strlen(text));
    }
    buf_free(&b);
    buf_free(&answer);
    return list;
}

static void report(Program *p, Component *c) {
    if (!c->cves.n) return;
    Buf names = {0};
    const char *fixed = NULL, *last = NULL;
    int unfixed = 0;
    for (int i = 0; i < c->cves.n; i++) {
        Cve *v = &c->cves.v[i];
        if (i < 4) buf_printf(&names, "%s%s%s%s", i ? ", " : "", v->id, v->severity ? arena_printf(" (%s)", v->severity) : "", v->exploited ? " (exploited)" : "");
        if (v->fixed && (!fixed || compare_versions(v->fixed, fixed) > 0)) fixed = v->fixed;
        if (!v->fixed && v->last && (!last || compare_versions(v->last, last) > 0)) last = v->last;
        unfixed += !v->fixed && !v->last;
    }
    if (c->cves.n > 4) buf_printf(&names, " and %d more", c->cves.n - 4);
    /* One version that is past all of them. */
    const char *advice = last && (!fixed || compare_versions(last, fixed) >= 0) ? arena_printf("Update it to a version after %s", last)
                         : fixed                                                ? arena_printf("Update it to %s or later", fixed)
                                                                                : "See the records";
    Diag *d = diag(c->m, SEV_WARNING, "KNOWN_VULNERABILITY", c->start, c->end,
                   "%s %s, which this uses, is in %d CVE record%s: %s. %s%s. A system package can carry the repairs under the old number", c->name, c->version,
                   c->cves.n, c->cves.n == 1 ? "" : "s", buf_str(&names), advice,
                   (fixed || last) && unfixed ? arena_printf("; %d name no repaired version", unfixed) : "");
    d->cwe = 1395; /* dependency on a vulnerable component */
    p->security++;
    buf_free(&names);
}

void check_cves(Program *p, bool native, Buf *json) {
    Inventory v = {.p = p};
    const char *failed = NULL;
    for (int i = 0; i < p->mods.n; i++) {
        v.m = p->mods.v[i];
        if (v.m != p->prelude) visit_nodes(v.m, take_stock, &v);
    }
    v.m = p->root;
#ifdef __GLIBC__
    if (native) add_component(&v, find_known("glibc"), gnu_get_libc_version(), 0, 0);
#endif
    (void)native;
    buf_puts(json, "{\"mode\":\"advanced\",\"source\":\"https://www.cve.org\",\"components\":[");
    for (int i = 0; i < v.parts.n; i++) {
        Component *c = &v.parts.v[i];
        look_up(c);
        if (c->failed) failed = c->failed;
        report(p, c);
        buf_puts(json, i ? ",{\"name\":" : "{\"name\":");
        json_cstr(json, c->name);
        buf_puts(json, ",\"version\":");
        json_cstr(json, c->version);
        buf_printf(json, ",\"checked\":%s,\"cves\":", c->failed ? "false" : "true");
        put_cves(json, c);
        buf_putc(json, '}');
    }
    /* For what the default scan found: the same kind of flaw elsewhere. */
    buf_puts(json, "],\"similar\":{");
    int seen[32], nseen = 0;
    for (int i = 0; i < p->diags.n; i++) {
        int cwe = p->diags.v[i]->cwe;
        bool done = !cwe || cwe == 1395 || nseen == 32;
        for (int j = 0; j < nseen; j++) done |= seen[j] == cwe;
        if (done) continue;
        const char *list = precedents(cwe, &failed);
        buf_printf(json, "%s\"CWE-%d\":%s", nseen ? "," : "", cwe, list);
        seen[nseen++] = cwe;
    }
    buf_printf(json, "},\"not_checked\":[%s],\"complete\":%s}", buf_str(&v.unknown), failed ? "false" : "true");
    if (failed) {
        /* Silence would look like a clean result. */
        diag(p->root, SEV_WARNING, "SCAN_INCOMPLETE", 0, 0, "the advanced security scan could not finish: %s", failed)->cwe = 0;
    }
    buf_free(&v.unknown);
}
