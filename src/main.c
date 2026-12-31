/* Factory: command line.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <unistd.h>

#include "host.h"
#include "json.h"
#include "mcp.h"
#include "prove.h"
#include "query.h"
#include "testgen.h"

/* Exit statuses, apart from those a program returns itself. */
enum { EXIT_OK = 0, EXIT_PROBLEMS = 1, EXIT_USAGE = 2, EXIT_FAULT = 3 };

static const char usage[] =
    "factory " FACTORY_VERSION " - a small language for code written by agents\n"
    "\n"
    "  factory check FILE [--json] [--strict]     types, effects, flow, holes\n"
    "  factory fmt FILE [--write | --check]       canonical form\n"
    "  factory fix FILE [--write]                 apply machine-applicable fixes\n"
    "  factory test FILE [--json] [--cases N] [--seed N] [--cache DIR]\n"
    "  factory prove FILE [NAME] [--json] [--cache DIR]\n"
    "  factory run FILE [--json] [GRANT...] [LIMIT...] [--record JOURNAL] [-- ARG...]\n"
    "  factory replay FILE JOURNAL [--json] [--allow-changed]\n"
    "  factory query FILE symbols | node ID | at LINE:COLUMN | refs NAME | impact NAME\n"
    "  factory edit FILE --node ID (--with TEXT | --delete | --before TEXT | --after TEXT)\n"
    "               [--expect-hash HASH] [--write]\n"
    "  factory rename FILE OLD NEW [--write]\n"
    "  factory ast FILE                           every node with its id and type\n"
    "  factory hash FILE                          content hashes\n"
    "  factory schema FILE [NAME]                 JSON Schema of functions or types\n"
    "  factory builtins                           the standard library\n"
    "  factory mcp [GRANT...] [LIMIT...]          serve these commands to an agent over stdio\n"
    "  factory explain [CODE]                     what a diagnostic means\n"
    "\n"
    "Grants:  --allow-read=DIR --allow-write=DIR --allow-env=NAME,... --allow-run=PROGRAM,...\n"
    "         --allow-net=HOST[:PORT],... --allow-clock --allow-random\n"
    "Limits:  --max-steps=N --max-memory=MB\n"
    "Status:  0 ok, 1 problems found, 2 usage, 3 fault; otherwise what main returned\n"
    "\n"
    "FILE may be - for standard input, except with --write, edit and rename.\n";

static int fail_usage(const char *fmt, const char *arg) {
    fputs("factory: ", stderr);
    fprintf(stderr, fmt, arg);
    fputs("\nRun `factory help` for the list of commands.\n", stderr);
    return EXIT_USAGE;
}

/* Options shared by the commands; each command rejects those it does not use. */
typedef struct {
    bool json, strict, write, check, allow_changed, delete;
    const char *node, *with, *before, *after, *expect_hash, *record;
    const char *allow_read, *allow_write, *cache;
    int cases;
    uint64_t seed;
    bool has_seed;
    uint64_t max_steps, max_mb;
    Host host;
    char *pos[8];
    int npos;
    char **rest;
    int nrest;
} Options;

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

/* `allowed` is a space-separated list of option names, with a space at both ends. */
static int parse_options(Options *o, int argc, char **argv, const char *allowed) {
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
                                            "--delete", "--allow-clock", "--allow-random"};
        bool *targets[] = {&o->json, &o->strict, &o->write, &o->check, &o->allow_changed, &o->delete,
                           &o->host.granted[CAP_CLOCK], &o->host.granted[CAP_RANDOM]};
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
        else if (strcmp(name, "--cases") == 0) {
            ok = parse_number(val, 1, 1000000, &num);
            if (ok) o->cases = (int)num;
        } else if (strcmp(name, "--seed") == 0) ok = o->has_seed = parse_number(val, 0, UINT64_MAX, &o->seed);
        else if (strcmp(name, "--max-steps") == 0) ok = parse_number(val, 1, UINT64_MAX / 2, &o->max_steps);
        else if (strcmp(name, "--max-memory") == 0) ok = parse_number(val, 1, 1u << 20, &o->max_mb);
        if (!ok) return fail_usage("bad value for `%s`", name);
    }
    return 0;
}

static Program *open_program(const char *path) {
    Program *p;
    if (strcmp(path, "-") == 0) {
        Buf src = {0};
        char tmp[65536];
        size_t n;
        while ((n = fread(tmp, 1, sizeof tmp, stdin)) > 0) buf_putn(&src, tmp, n);
        if (memchr(buf_str(&src), 0, src.len)) src.p[0] = 0; /* never valid source */
        p = load_program("stdin.fact", buf_str(&src));
        buf_free(&src);
    } else {
        errno = 0;
        p = load_program(path, NULL);
        if (!p) fprintf(stderr, "factory: cannot read `%s`: %s\n", path, strerror(errno));
    }
    return p;
}

static void emit(Buf *b) {
    fwrite(buf_str(b), 1, b->len, stdout);
    fflush(stdout);
    buf_free(b);
}

static int cmd_check(Options *o, Program *p) {
    Buf b = {0};
    check_program(p);
    bool ok = !p->errors && !(o->strict && (p->warnings || p->holes));
    if (o->json) {
        buf_printf(&b, "{\"ok\":%s,\"complete\":%s,\"errors\":%d,\"warnings\":%d,\"holes\":%d,\"diagnostics\":",
                   ok ? "true" : "false", ok && !p->holes ? "true" : "false", p->errors, p->warnings, p->holes);
        diags_json(p, &b);
        buf_puts(&b, "}\n");
    } else {
        diags_text(p, &b);
        buf_printf(&b, "%s: %d error%s, %d warning%s, %d hole%s\n", ok ? "ok" : "failed", p->errors,
                   p->errors == 1 ? "" : "s", p->warnings, p->warnings == 1 ? "" : "s", p->holes,
                   p->holes == 1 ? "" : "s");
    }
    emit(&b);
    return ok ? EXIT_OK : EXIT_PROBLEMS;
}

/* Check before running; on errors, report them and return false. */
static bool ready(Options *o, Program *p) {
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

static int write_back(const char *path, Buf *src) {
    if (strcmp(path, "-") == 0) return fail_usage("standard input cannot be written back%s", "");
    if (write_file_atomic(path, buf_str(src), src->len)) return EXIT_OK;
    fprintf(stderr, "factory: cannot write `%s`: %s\n", path, strerror(errno));
    return EXIT_PROBLEMS;
}

static int print_syntax_errors(Program *p) {
    Buf b = {0};
    diags_text(p, &b);
    fputs(buf_str(&b), stderr);
    buf_free(&b);
    return EXIT_PROBLEMS;
}

static int cmd_fmt(Options *o, Program *p) {
    if (!p->root->parsed_ok) return print_syntax_errors(p);
    Buf b = {0};
    fmt_module(&b, p->root);
    bool same = b.len == (size_t)p->root->len && memcmp(buf_str(&b), p->root->src, b.len) == 0;
    int r = EXIT_OK;
    if (o->check) {
        r = same ? EXIT_OK : EXIT_PROBLEMS;
        if (!same) fprintf(stderr, "%s is not in canonical form\n", p->root->path);
    } else if (o->write) {
        if (!same) r = write_back(o->pos[0], &b);
    } else {
        emit(&b);
    }
    buf_free(&b);
    return r;
}

static int fix_order(const void *a, const void *b) {
    const Fix *x = a, *y = b;
    return x->start != y->start ? x->start - y->start : x->end - y->end;
}

static int cmd_fix(Options *o, Program *p) {
    const char *path = p->root->path;
    int applied = 0;
    for (int pass = 0; pass < 20; pass++) {
        check_program(p);
        VEC(Fix) fixes = {0};
        for (int i = 0; i < p->diags.n; i++) {
            Diag *d = p->diags.v[i];
            if (d->mod == p->root && d->fixes.n == 1 && d->fixes.v[0].kind == FIX_MACHINE)
                vec_push(fixes, d->fixes.v[0]);
        }
        if (!fixes.n) break;
        qsort(fixes.v, (size_t)fixes.n, sizeof *fixes.v, fix_order);
        Buf b = {0};
        int pos = 0;
        for (int i = 0; i < fixes.n; i++) {
            Fix *f = &fixes.v[i];
            if (f->start < pos || (i && f->start == fixes.v[i - 1].start)) continue; /* next pass */
            buf_putn(&b, p->root->src + pos, (size_t)(f->start - pos));
            buf_puts(&b, f->text);
            pos = f->end;
            applied++;
        }
        buf_puts(&b, p->root->src + pos);
        p = load_program(path, buf_str(&b));
        buf_free(&b);
        free(fixes.v);
    }
    Buf src = {0};
    if (p->root->parsed_ok) fmt_module(&src, p->root);
    else buf_putn(&src, p->root->src, (size_t)p->root->len);
    int r = EXIT_OK;
    if (o->write) {
        r = write_back(o->pos[0], &src);
        buf_free(&src);
    } else {
        emit(&src);
    }
    fprintf(stderr, "applied %d fix%s; %d error%s left\n", applied, applied == 1 ? "" : "es", p->errors,
            p->errors == 1 ? "" : "s");
    return r ? r : p->errors ? EXIT_PROBLEMS : EXIT_OK;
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

static int open_folder(const char *path) { return path ? open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC) : -1; }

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

static Decl *find_main(Program *p) {
    Decl *d = find_symbol(p->root, "main");
    return d && d->kind == D_FN ? d : NULL;
}

static int cmd_run(Options *o, Program *p) {
    static const char *const flag[CAP_COUNT] = {"", "--allow-read=DIR", "--allow-write=DIR", "--allow-env=NAME",
                                                "--allow-clock", "--allow-random", "--allow-run=PROGRAM", "--allow-net=HOST"};
    Host *h = &o->host;
    if (!ready(o, p)) return EXIT_PROBLEMS;
    Decl *entry = find_main(p);
    if (!entry) return refuse(o, "no_main", "the file has no `main` function");
    Buf missing = {0};
    for (int i = 0; i < entry->params.n; i++) {
        Type *t = entry->params.v[i].te->type;
        if (t->kind == TY_CAP && !h->granted[t->cap])
            buf_printf(&missing, "%s%s (%s)", missing.len ? ", " : "", cap_names[t->cap], flag[t->cap]);
    }
    if (missing.len) return refuse(o, "not_granted", arena_printf("`main` asks for authority that was not granted: %s", buf_str(&missing)));
    h->read_fd = open_folder(o->allow_read);
    if (o->allow_read && h->read_fd < 0)
        return refuse(o, "bad_grant", arena_printf("cannot open folder `%s`: %s", o->allow_read, strerror(errno)));
    h->write_fd = open_folder(o->allow_write);
    if (o->allow_write && h->write_fd < 0)
        return refuse(o, "bad_grant", arena_printf("cannot open folder `%s`: %s", o->allow_write, strerror(errno)));
    for (int i = 0; i < o->nrest; i++)
        if (utf8_count(o->rest[i], strlen(o->rest[i])) < 0) return refuse(o, "bad_argument", "an argument is not valid UTF-8");
    if (o->record) {
        /* A journal holds whatever the program read, so only its owner may open it. */
        int fd = open(o->record, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        h->journal = fd < 0 ? NULL : fdopen(fd, "w");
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

static int cmd_replay(Options *o, Program *p) {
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

/* ---- dispatch ---- */

static const struct {
    const char *name, *options;
    int min, max; /* positional arguments, including FILE */
} commands[] = {
    {"check", " json strict ", 1, 1},
    {"fmt", " write check ", 1, 1},
    {"fix", " write ", 1, 1},
    {"test", " json cases seed cache ", 1, 1},
    {"prove", " json cache ", 1, 2},
    {"run", " json allow-read allow-write allow-env allow-run allow-net allow-clock allow-random max-steps max-memory record seed args ", 1, 1},
    {"replay", " json allow-changed max-steps max-memory ", 2, 2},
    {"query", " ", 2, 3},
    {"edit", " node with delete before after expect-hash write ", 1, 1},
    {"rename", " write ", 3, 3},
    {"ast", " ", 1, 1},
    {"hash", " ", 1, 1},
    {"schema", " ", 1, 2},
    {"builtins", " ", 0, 0},
    {"mcp", " allow-read allow-write allow-env allow-run allow-net allow-clock allow-random max-steps max-memory ", 0, 0},
    {"explain", " ", 0, 1},
};

static int real_main(int argc, char **argv) {
    const char *cmd = argc > 1 ? argv[1] : "";
    if (!*cmd || strcmp(cmd, "help") == 0 || strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0) {
        fputs(usage, *cmd ? stdout : stderr);
        return *cmd ? EXIT_OK : EXIT_USAGE;
    }
    if (strcmp(cmd, "version") == 0 || strcmp(cmd, "--version") == 0) {
        puts("factory " FACTORY_VERSION);
        return EXIT_OK;
    }
    size_t c = 0, count = sizeof commands / sizeof *commands;
    while (c < count && strcmp(commands[c].name, cmd) != 0) c++;
    if (c == count) return fail_usage("unknown command `%s`", cmd);
    Options o = {.cases = 100};
    host_init(&o.host);
    int bad = parse_options(&o, argc - 2, argv + 2, commands[c].options);
    if (bad) return bad;
    if (o.npos < commands[c].min || o.npos > commands[c].max) return fail_usage("wrong number of arguments for `%s`", cmd);

    Buf b = {0};
    int r = EXIT_OK;
    if (strcmp(cmd, "builtins") == 0) {
        for (int i = 0; i < B_COUNT; i++) buf_printf(&b, "%s\n    %s\n", builtins[i].sig, builtins[i].doc);
        emit(&b);
        return r;
    }
    if (strcmp(cmd, "mcp") == 0) return serve_mcp(real_main, argv + 2, argc - 2);
    if (strcmp(cmd, "explain") == 0) {
        if (!o.npos) diag_codes(&b);
        else if (!diag_explain(o.pos[0])) return fail_usage("there is no diagnostic `%s`", o.pos[0]);
        else buf_printf(&b, "%s\n", diag_explain(o.pos[0]));
        emit(&b);
        return r;
    }
    const char *path = o.pos[0];
    if (strcmp(cmd, "edit") == 0) {
        int modes = (o.with != NULL) + (o.before != NULL) + (o.after != NULL) + o.delete;
        if (!o.node || modes != 1) return fail_usage("edit needs --node and one of --with, --before, --after, --delete%s", "");
        EditKind k = o.with ? EDIT_REPLACE : o.before ? EDIT_BEFORE : o.after ? EDIT_AFTER : EDIT_DELETE;
        r = cmd_edit(path, k, o.node, o.with ? o.with : o.before ? o.before : o.after ? o.after : "", o.expect_hash, o.write, &b);
        emit(&b);
        return r;
    }
    if (strcmp(cmd, "rename") == 0) {
        r = cmd_rename(path, o.pos[1], o.pos[2], o.write, &b);
        emit(&b);
        return r;
    }

    Program *p = open_program(path);
    if (!p) return EXIT_USAGE;
    if (strcmp(cmd, "check") == 0) return cmd_check(&o, p);
    if (strcmp(cmd, "fmt") == 0) return cmd_fmt(&o, p);
    if (strcmp(cmd, "fix") == 0) return cmd_fix(&o, p);
    if (strcmp(cmd, "run") == 0) r = cmd_run(&o, p);
    else if (strcmp(cmd, "replay") == 0) r = cmd_replay(&o, p);
    else if (strcmp(cmd, "test") == 0) {
        if (!ready(&o, p)) return EXIT_PROBLEMS;
        Cache *cache = o.cache ? cache_open(o.cache) : NULL;
        if (o.cache && !cache) return fail_usage("cannot open the cache `%s`", o.cache);
        r = run_tests(p, o.cases, o.seed, cache, o.json, &b);
        cache_close(cache);
        emit(&b);
    } else if (strcmp(cmd, "prove") == 0) {
        if (!ready(&o, p)) return EXIT_PROBLEMS;
        if (o.npos > 1 && !find_symbol(p->root, o.pos[1])) return fail_usage("there is no declaration `%s`", o.pos[1]);
        Cache *cache = o.cache ? cache_open(o.cache) : NULL;
        if (o.cache && !cache) return fail_usage("cannot open the cache `%s`", o.cache);
        r = run_proofs(p, o.npos > 1 ? o.pos[1] : NULL, cache, o.json, &b);
        cache_close(cache);
        emit(&b);
    } else {
        o.json = true;
        if (!p->root->parsed_ok) return ready(&o, p), EXIT_PROBLEMS;
        /* Queries work on programs with type errors; schemas and hashes need sound ones. */
        if (strcmp(cmd, "hash") == 0 || strcmp(cmd, "schema") == 0) {
            if (!ready(&o, p)) return EXIT_PROBLEMS;
        } else {
            check_program(p);
        }
        if (strcmp(cmd, "ast") == 0) r = cmd_ast(p, &b);
        else if (strcmp(cmd, "hash") == 0) r = cmd_hash(p, &b);
        else if (strcmp(cmd, "schema") == 0) r = cmd_schema(p, o.npos > 1 ? o.pos[1] : NULL, &b);
        else r = cmd_query(p, o.npos - 1, o.pos + 1, &b);
        emit(&b);
    }
    host_free(&o.host);
    return r;
}

/* Programs may recurse deeply, so everything runs on a thread with a large stack. */

typedef struct {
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
    s->status = real_main(s->argc, s->argv);
    return NULL;
}

int main(int argc, char **argv) {
    Start s = {argc, argv, 0, EXIT_USAGE};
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
