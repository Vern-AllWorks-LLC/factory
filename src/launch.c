/* Factory: options, and running a checked program.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include "launch.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "query.h"
#include "secure.h"

int fail_usage(const char *fmt, const char *arg) {
    fputs("factory: ", stderr);
    fprintf(stderr, fmt, arg);
    fputs("\nRun `factory help` for the list of commands.\n", stderr);
    return EXIT_USAGE;
}

static bool split_names(const char *s, void *vec) {
    VEC(const char *) *v = vec;
    for (;;) {
        size_t n = strcspn(s, ",");
        if (n == 0) return false;
        vec_push(*v, arena_strn(s, n));
        if (!s[n]) return true;
        s += n + 1;
    }
}

static bool parse_number(const char *s, uint64_t min, uint64_t max, uint64_t *out) {
    char *end;
    errno = 0;
    unsigned long long v = strtoull(s, &end, 10);
    if (errno || *end || !*s || *s == '-' || v < min || v > max) return false;
    *out = v;
    return true;
}

int parse_options(Options *o, int argc, char **argv, const char *allowed) {
    for (int i = 0; i < argc; i++) {
        char *a = argv[i];
        if (strcmp(a, "--") == 0) {
            if (!strstr(allowed, " args ")) return fail_usage("this command takes no program arguments%s", "");
            o->rest = argv + i + 1;
            o->nrest = argc - i - 1;
            return 0;
        }
        if (strncmp(a, "--", 2) != 0) {
            if (o->npos == 8) return fail_usage("unexpected argument `%s`", a);
            o->pos[o->npos++] = a;
            continue;
        }
        char *eq = strchr(a, '=');
        size_t n = eq ? (size_t)(eq - a) : strlen(a);
        char name[40];
        if (n >= sizeof name) return fail_usage("unknown option `%s`", a);
        memcpy(name, a, n);
        name[n] = 0;
        if (!strstr(allowed, arena_printf(" %s ", name + 2)))
            return fail_usage("this command has no option `%s`", name);
        static const char *const flags[] = {"--json", "--strict", "--write", "--check", "--allow-changed",
                                            "--delete", "--allow-clock", "--allow-random", "--tests", "--emit-c"};
        bool *targets[] = {&o->json, &o->strict, &o->write, &o->check, &o->allow_changed, &o->delete,
                           &o->host.granted[CAP_CLOCK], &o->host.granted[CAP_RANDOM], &o->tests, &o->emit_c};
        bool is_flag = false;
        for (size_t k = 0; k < sizeof flags / sizeof *flags; k++)
            if (strcmp(name, flags[k]) == 0) *targets[k] = is_flag = true;
        if (is_flag) {
            if (eq) return fail_usage("option `%s` takes no value", name);
            continue;
        }
        const char *val = eq ? eq + 1 : i + 1 < argc ? argv[++i] : NULL;
        if (!val) return fail_usage("option `%s` needs a value", name);
        uint64_t num;
        bool ok = true;
        if (strcmp(name, "--node") == 0) o->node = val;
        else if (strcmp(name, "--with") == 0) o->with = val;
        else if (strcmp(name, "--batch") == 0) o->batch = val;
        else if (strcmp(name, "--before") == 0) o->before = val;
        else if (strcmp(name, "--after") == 0) o->after = val;
        else if (strcmp(name, "--expect-hash") == 0) o->expect_hash = val;
        else if (strcmp(name, "--record") == 0) o->record = val;
        else if (strcmp(name, "--allow-read") == 0) o->allow_read = val, o->host.granted[CAP_FILE_READ] = true;
        else if (strcmp(name, "--allow-write") == 0) o->allow_write = val, o->host.granted[CAP_FILE_WRITE] = true;
        else if (strcmp(name, "--allow-env") == 0)
            ok = split_names(val, &o->host.env_names), o->host.granted[CAP_ENV] = true;
        else if (strcmp(name, "--allow-run") == 0)
            ok = split_names(val, &o->host.programs), o->host.granted[CAP_PROCESS] = true;
        else if (strcmp(name, "--allow-net") == 0) ok = split_names(val, &o->host.hosts), o->host.granted[CAP_NET] = true;
        else if (strcmp(name, "--cache") == 0) o->cache = val;
        else if (strcmp(name, "--output") == 0) o->output = val;
        else if (strcmp(name, "--cases") == 0) {
            ok = parse_number(val, 1, 1000000, &num);
            if (ok) o->cases = (int)num;
        } else if (strcmp(name, "--seed") == 0) ok = o->has_seed = parse_number(val, 0, UINT64_MAX, &o->seed);
        else if (strcmp(name, "--max-steps") == 0) ok = parse_number(val, 1, UINT64_MAX / 2, &o->max_steps);
        else if (strcmp(name, "--max-memory") == 0) ok = parse_number(val, 1, 1u << 20, &o->max_mb);
        else if (strcmp(name, "--max-time") == 0) ok = parse_number(val, 1, 1u << 31, &o->max_time);
        if (!ok) return fail_usage("bad value for `%s`", name);
    }
    return 0;
}

void emit(Buf *b) {
    fwrite(buf_str(b), 1, b->len, stdout);
    fflush(stdout);
    buf_free(b);
}

bool ready(Options *o, Program *p) {
    check_program(p);
    if (!p->errors) return true;
    Buf b = {0};
    if (o->json) {
        buf_puts(&b, "{\"ok\":false,\"diagnostics\":");
        diags_json(p, &b);
        buf_puts(&b, "}\n");
        emit(&b);
    } else {
        diags_text(p, &b);
        fputs(buf_str(&b), stderr);
        buf_free(&b);
    }
    return false;
}

/* ---- run and replay ---- */

typedef struct {
    Decl *main;
    char **argv;
    int argc;
    int64_t status;
} Launch;

static void launch(Interp *in, void *arg) {
    Launch *l = arg;
    Value args[1 + CAP_COUNT];
    int n = l->main->params.n;
    for (int i = 0; i < n; i++) {
        Type *t = l->main->params.v[i].te->type;
        if (t->kind == TY_CAP) {
            args[i] = new_cap(in, t->cap, "");
            continue;
        }
        args[i] = new_list(in, 0);
        for (int j = 0; j < l->argc; j++)
            list_push(in, args[i].u.o, new_text(in, l->argv[j], strlen(l->argv[j])));
    }
    l->status = call_function(in, l->main, args, NULL).u.i;
    if (l->status < 0 || l->status > 255)
        raise_fault(in, "invalid_argument", l->main->mod, l->main->name_start, l->main->name_end,
                    "`main` returned %lld; an exit status is 0 to 255", (long long)l->status);
}

static int refuse(Options *o, const char *kind, const char *msg) {
    if (!o->json) {
        fprintf(stderr, "factory: %s\n", msg);
    } else {
        Buf b = {0};
        buf_printf(&b, "{\"ok\":false,\"error\":{\"kind\":\"%s\",\"message\":", kind);
        json_cstr(&b, msg);
        buf_puts(&b, "}}\n");
        emit(&b);
    }
    return EXIT_USAGE;
}

/* The last journal line: how the run ended. */
static void put_end(Buf *b, bool ok, int64_t status, const char *fault_kind) {
    if (ok) buf_printf(b, "{\"end\":\"exit\",\"exit_code\":%lld}", (long long)status);
    else buf_printf(b, "{\"end\":\"fault\",\"fault\":\"%s\"}", fault_kind);
}

static int execute(Options *o, Program *p, Decl *entry, char **argv, int argc) {
    Host *h = &o->host;
    Interp in;
    interp_init(&in, p, h);
    if (o->max_steps) in.max_steps = o->max_steps;
    Cancel limit = {.deadline = o->max_time ? os_monotonic_ms() + (int64_t)o->max_time : 0};
    if (o->max_time) in.cancel = &limit;
    if (o->max_mb) in.max_mem = (size_t)o->max_mb << 20;
    h->capture = o->json;
    if (o->has_seed) h->seeded = true, h->seed = o->seed;
    Launch l = {entry, argv, argc, 0};
    bool ok = interp_protect(&in, launch, &l);
    fflush(stdout);
    Buf end = {0};
    put_end(&end, ok, l.status, in.fault.kind);
    if (h->journal && (fprintf(h->journal, "%s\n", buf_str(&end)) < 0 || fflush(h->journal) != 0))
        fputs("factory: the journal could not be written\n", stderr);
    bool same = true;
    if (h->replaying) {
        JournalLine *last = &h->lines.v[h->lines.n - 1];
        same = last->len == end.len && memcmp(last->text, end.p, end.len) == 0;
        /* After a fault, how far cancelled tasks got is a matter of timing. */
        if (ok) same &= atomic_load(&h->effects) == (unsigned long long)(h->lines.n - 2);
    }
    buf_free(&end);
    if (o->json) {
        Buf b = {0};
        buf_printf(&b, "{\"ok\":%s", ok && l.status == 0 ? "true" : "false");
        if (ok) buf_printf(&b, ",\"exit_code\":%lld", (long long)l.status);
        if (h->replaying) buf_printf(&b, ",\"same_outcome\":%s", same ? "true" : "false");
        buf_puts(&b, ",\"stdout\":");
        json_str(&b, buf_str(&h->out), h->out.len);
        buf_puts(&b, ",\"stderr\":");
        json_str(&b, buf_str(&h->err), h->err.len);
        buf_printf(&b, ",\"effects\":%llu,\"steps\":%llu", (unsigned long long)atomic_load(&h->effects),
                   (unsigned long long)in.steps);
        if (!ok) {
            buf_puts(&b, ",\"fault\":");
            fault_json(&b, &in.fault);
        }
        if (p->security && !o->quiet) {
            buf_puts(&b, ",\"security\":");
            security_json(p, &b);
        }
        buf_puts(&b, "}\n");
        emit(&b);
    } else {
        if (!ok) {
            Buf b = {0};
            fault_text(&b, &in.fault);
            fputs(buf_str(&b), stderr);
            buf_free(&b);
        }
        if (h->replaying)
            fprintf(stderr, "replay: %s\n", same ? "same outcome as the recording" : "the outcome differs from the recording");
    }
    interp_free(&in);
    return ok ? (int)l.status : EXIT_FAULT;
}

Decl *find_main(Program *p) {
    Decl *d = find_symbol(p->root, "main");
    return d && d->kind == D_FN ? d : NULL;
}

/* Say what the security scan found, and what the grants open up. */
static void report_security(Options *o, Program *p) {
    if (o->json) return; /* it is part of the answer */
    Buf b = {0};
    security_text(p, &b);
    fputs(buf_str(&b), stderr);
    buf_free(&b);
    const char *folders[] = {o->allow_read, o->allow_write}, *names[] = {"--allow-read", "--allow-write"}, *home = getenv("HOME");
#ifdef _WIN32
    home = getenv("USERPROFILE");
#endif
    for (int i = 0; i < 2; i++) {
        const char *f = folders[i];
        if (f && (strcmp(f, "/") == 0 || (f[0] && f[1] == ':' && strlen(f) <= 3) || (home && strcmp(f, home) == 0)))
            fprintf(stderr, "factory: security: %s=%s opens far more than most programs need; name the folder it works in\n", names[i], f);
    }
    for (int i = 0; i < o->host.programs.n; i++)
        if (is_interpreter(o->host.programs.v[i]))
            fprintf(stderr, "factory: security: --allow-run=%s lets the program do anything that you can do\n", o->host.programs.v[i]);
}

int cmd_run(Options *o, Program *p) {
    static const char *const flag[CAP_COUNT] = {"", "--allow-read=DIR", "--allow-write=DIR", "--allow-env=NAME",
                                                "--allow-clock", "--allow-random", "--allow-run=PROGRAM", "--allow-net=HOST", "only a host program"};
    Host *h = &o->host;
    if (!ready(o, p)) return EXIT_PROBLEMS;
    Decl *entry = find_main(p);
    if (!entry) return refuse(o, "no_main", "the file has no `main` function");
    if (!o->quiet) report_security(o, p);
    Buf missing = {0};
    for (int i = 0; i < entry->params.n; i++) {
        Type *t = entry->params.v[i].te->type;
        if (t->kind == TY_CAP && !h->granted[t->cap])
            buf_printf(&missing, "%s%s (%s)", missing.len ? ", " : "", cap_names[t->cap], flag[t->cap]);
    }
    if (missing.len) return refuse(o, "not_granted", arena_printf("`main` asks for authority that was not granted: %s", buf_str(&missing)));
    const char *bad = NULL;
    if (o->allow_read && !(h->read_folder = os_open_folder(o->allow_read, &bad)))
        return refuse(o, "bad_grant", arena_printf("cannot open folder `%s`: %s", o->allow_read, bad));
    if (o->allow_write && !(h->write_folder = os_open_folder(o->allow_write, &bad)))
        return refuse(o, "bad_grant", arena_printf("cannot open folder `%s`: %s", o->allow_write, bad));
    for (int i = 0; i < o->nrest; i++)
        if (utf8_count(o->rest[i], strlen(o->rest[i])) < 0) return refuse(o, "bad_argument", "an argument is not valid UTF-8");
    if (o->record) {
        /* A journal holds whatever the program read, so only its owner may open it. */
        h->journal = os_create_private(o->record);
        if (!h->journal)
            return refuse(o, "bad_journal", arena_printf("cannot create journal `%s`: %s", o->record, strerror(errno)));
        char hash[65];
        program_hash(p, hash);
        Buf b = {0};
        buf_printf(&b, "{\"journal\":1,\"factory\":\"%s\",\"program\":\"%s\",\"file\":", FACTORY_VERSION, hash);
        json_cstr(&b, p->root->path);
        buf_puts(&b, ",\"arguments\":[");
        for (int i = 0; i < o->nrest; i++) {
            if (i) buf_putc(&b, ',');
            json_cstr(&b, o->rest[i]);
        }
        buf_puts(&b, "],\"granted\":{");
        for (int i = 0, n = 0; i < CAP_COUNT; i++)
            if (h->granted[i]) buf_printf(&b, "%s\"%s\":true", n++ ? "," : "", cap_names[i]);
        buf_puts(&b, "}}\n");
        fputs(buf_str(&b), h->journal);
        buf_free(&b);
    }
    return execute(o, p, entry, o->rest, o->nrest);
}

typedef struct {
    const char *text;
    size_t n;
    char **argv;
    int argc;
    bool ok;
} ArgList;

static void decode_arguments(Interp *in, void *arg) {
    ArgList *a = arg;
    Type *text = type_make(TY_TEXT, NULL, NULL, NULL, 0, NULL);
    Value v;
    Buf err = {0};
    a->ok = json_decode(in, a->text, a->n, type_make(TY_LIST, text, NULL, NULL, 0, NULL), &v, &err);
    buf_free(&err);
    if (!a->ok) return;
    a->argc = (int)v.u.o->n;
    a->argv = arena(((size_t)a->argc + 1) * sizeof *a->argv);
    for (int i = 0; i < a->argc; i++) {
        Obj *t = v.u.o->u.v[i].u.o;
        a->argv[i] = arena_strn(t->u.s, (size_t)t->n);
    }
}

int cmd_replay(Options *o, Program *p) {
    Host *h = &o->host;
    if (!ready(o, p)) return EXIT_PROBLEMS;
    Decl *entry = find_main(p);
    if (!entry) return refuse(o, "no_main", "the file has no `main` function");
    if (!read_file(o->pos[1], &h->recorded))
        return refuse(o, "bad_journal", arena_printf("cannot read journal `%s`: %s", o->pos[1], strerror(errno)));
    const char *line, *v;
    size_t n, vn;
    char hash[65];
    index_journal(h);
    line = h->lines.n ? h->lines.v[0].text : "";
    n = h->lines.n ? h->lines.v[0].len : 0;
    if (!json_member(line, n, "journal", &v, &vn) || vn != 1 || v[0] != '1' ||
        !json_member(line, n, "program", &v, &vn) || vn != 66)
        return refuse(o, "bad_journal", "this is not a journal that this version can read");
    program_hash(p, hash);
    if (memcmp(v + 1, hash, 64) != 0 && !o->allow_changed)
        return refuse(o, "program_changed",
                      "the program is not the one that was recorded; pass --allow-changed to try it on the recorded inputs");
    const char *granted;
    size_t gn;
    if (!json_member(line, n, "granted", &granted, &gn)) return refuse(o, "bad_journal", "the journal header is damaged");
    for (int i = 0; i < CAP_COUNT; i++) h->granted[i] = json_member(granted, gn, cap_names[i], &v, &vn);
    ArgList a = {0};
    Interp in;
    interp_init(&in, p, NULL);
    bool ok = json_member(line, n, "arguments", &a.text, &a.n) && interp_protect(&in, decode_arguments, &a) && a.ok;
    interp_free(&in);
    if (!ok) return refuse(o, "bad_journal", "the journal header is damaged");
    h->replaying = true;
    return execute(o, p, entry, a.argv, a.argc);
}

typedef struct {
    int (*fn)(int, char **);
    int argc;
    char **argv;
    size_t stack;
    int status;
} Start;

static void *thread_main(void *arg) {
    Start *s = arg;
    char here;
    /* Leave room below the limit for the work done while reporting a fault. */
    main_stack_limit = (uintptr_t)&here - (s->stack - s->stack / 8);
    s->status = s->fn(s->argc, s->argv);
    return NULL;
}

int on_big_stack(int (*fn)(int, char **), int argc, char **argv) {
    Start s = {fn, argc, argv, 0, EXIT_USAGE};
    os_setup();
    static const size_t sizes[] = {(size_t)512 << 20, (size_t)64 << 20, (size_t)8 << 20};
    for (size_t i = 0; i < sizeof sizes / sizeof *sizes; i++) {
        pthread_attr_t attr;
        pthread_t t;
        pthread_attr_init(&attr);
        s.stack = sizes[i];
        bool ok = pthread_attr_setstacksize(&attr, s.stack) == 0 && pthread_create(&t, &attr, thread_main, &s) == 0;
        pthread_attr_destroy(&attr);
        if (!ok) continue;
        pthread_join(t, NULL);
        fflush(stdout);
        return s.status;
    }
    fputs("factory: cannot create the evaluator thread\n", stderr);
    return 70;
}
