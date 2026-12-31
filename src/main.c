/* Factory: command line.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "add.h"
#include "bridge.h"
#include "build.h"
#include "json.h"
#include "launch.h"
#include "lsp.h"
#include "mcp.h"
#include "prove.h"
#include "project.h"
#include "query.h"
#include "secure.h"
#include "testgen.h"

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
    "  factory build FILE --output OUT [GRANT...] [LIMIT...] [--tests | --emit-c]\n"
    "                                             a native program; the grants are fixed in it\n"
    "  factory call FILE FUNCTION [ARGUMENTS [OPTIONS]]   one function, with JSON in and out\n"
    "  factory serve FILE                         calls over stdio, for other languages\n"
    "  factory query FILE symbols | node ID | at LINE:COLUMN | refs NAME | impact NAME\n"
    "  factory edit FILE --node ID (--with TEXT | --delete | --before TEXT | --after TEXT)\n"
    "               [--expect-hash HASH] [--write]\n"
    "  factory edit --batch EDITS [--write]       several edits as JSON, in several files: all or none\n"
    "  factory rename FILE OLD NEW [--write]      in all files of the project\n"
    "  factory add URL [NAME] [--write]           a shared file and its imports, into packages/\n"
    "  factory ast FILE                           every node with its id and type\n"
    "  factory hash FILE                          content hashes\n"
    "  factory schema FILE [NAME]                 JSON Schema of functions or types\n"
    "  factory builtins                           the standard library\n"
    "  factory mcp [GRANT...] [LIMIT...]          serve these commands to an agent over stdio\n"
    "  factory lsp                                language server for editors\n"
    "  factory explain [CODE]                     what a diagnostic means\n"
    "\n"
    "Grants:  --allow-read=DIR --allow-write=DIR --allow-env=NAME,... --allow-run=PROGRAM,...\n"
    "         --allow-net=HOST[:PORT],... --allow-clock --allow-random\n"
    "Scan:    FACTORY_SECURITY=default looks for vulnerabilities in the code. `advanced` also asks cve.org\n"
    "         about the software the code uses. It works with check, fix and build.\n"
    "Limits:  --max-steps=N --max-memory=MB --max-time=MS\n"
    "Status:  0 ok, 1 problems found, 2 usage, 3 fault; otherwise what main returned\n"
    "\n"
    "FILE may be - for standard input, except with --write, edit and rename. check, test, prove, fmt and\n"
    "fix also take a folder. The project is what lies below the folder where factory is started.\n";

static void read_stdin(Buf *b) {
    char tmp[65536];
    size_t n;
    while ((n = fread(tmp, 1, sizeof tmp, stdin)) > 0) buf_putn(b, tmp, n);
}

static Program *open_program(const char *path) {
    Program *p;
    if (strcmp(path, "-") == 0) {
        Buf src = {0};
        read_stdin(&src);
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

static int cmd_check(Options *o, Program *p) {
    Buf b = {0};
    check_program(p);
    Buf advanced = {0};
    if (!p->errors && security_mode() == SECURITY_ADVANCED) check_cves(p, false, &advanced);
    bool ok = !p->errors && !(o->strict && (p->warnings || p->holes));
    if (o->json) {
        buf_printf(&b, "{\"ok\":%s,\"complete\":%s,\"errors\":%d,\"warnings\":%d,\"holes\":%d,\"security\":%d,",
                   ok ? "true" : "false", ok && !p->holes ? "true" : "false", p->errors, p->warnings, p->holes, p->security);
        if (advanced.len) buf_printf(&b, "\"security_scan\":%s,", buf_str(&advanced));
        buf_puts(&b, "\"diagnostics\":");
        diags_json(p, &b);
        buf_puts(&b, "}\n");
    } else if (o->folder) {
        diags_text(p, &b); /* the total comes at the end */
    } else {
        diags_text(p, &b);
        int plain = p->warnings - p->security;
        buf_printf(&b, "%s: %d error%s, %d warning%s, %d hole%s, %d security finding%s\n", ok ? "ok" : "failed", p->errors,
                   p->errors == 1 ? "" : "s", plain, plain == 1 ? "" : "s", p->holes, p->holes == 1 ? "" : "s", p->security,
                   p->security == 1 ? "" : "s");
    }
    buf_free(&advanced);
    emit(&b);
    return ok ? EXIT_OK : EXIT_PROBLEMS;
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
            /* In an advanced scan, what makes the program safer is applied as well. */
            bool safer = d->cwe && security_mode() == SECURITY_ADVANCED;
            if (d->mod == p->root && d->fixes.n == 1 && (d->fixes.v[0].kind == FIX_MACHINE || safer))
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
    if (security_mode() == SECURITY_ADVANCED && !p->errors) {
        /* What is left needs a person, such as an update of the system. */
        Buf report = {0}, advanced = {0};
        check_cves(p, false, &advanced);
        security_text(p, &report);
        fputs(buf_str(&report), stderr);
        buf_free(&report);
        buf_free(&advanced);
    }
    fprintf(stderr, "applied %d fix%s; %d error%s and %d security finding%s left\n", applied, applied == 1 ? "" : "es", p->errors,
            p->errors == 1 ? "" : "s", p->security, p->security == 1 ? "" : "s");
    return r ? r : p->errors ? EXIT_PROBLEMS : EXIT_OK;
}

/* ---- dispatch ---- */

static int one_file(const char *cmd, Options *o, Program *p, int argc, char **argv);

/* check, test, prove, fmt or fix for every file below a folder. */
static int whole_folder(const char *cmd, Options *o, int argc, char **argv) {
    Files files = {0};
    const char *error = project_files(o->pos[0], &files);
    if (error) return fail_usage("cannot list the files: %s", error);
    if (!files.n) return fail_usage("there are no .fact files in `%s`", o->pos[0]);
    if (o->npos > 1) return fail_usage("a name needs a file, not a folder: `%s`", o->pos[1]);
    if (strcmp(cmd, "fmt") == 0 && !o->write && !o->check) return fail_usage("fmt of a folder needs --write or --check%s", "");
    if (strcmp(cmd, "fix") == 0 && !o->write) return fail_usage("fix of a folder needs --write%s", "");
    int worst = EXIT_OK, bad = 0;
    bool quiet = strcmp(cmd, "check") == 0 || strcmp(cmd, "fmt") == 0;
    o->folder = true;
    if (o->json) fputs("[", stdout);
    for (int i = 0; i < files.n; i++) {
        Heap *heap = heap_new(NULL), *before = heap_use(heap);
        if (o->json) {
            Buf name = {0};
            json_cstr(&name, files.v[i]);
            printf("%s{\"file\":%s,\"result\":", i ? "," : "", buf_str(&name));
            buf_free(&name);
        } else if (!quiet) {
            printf("%s\n", files.v[i]);
        }
        fflush(stdout);
        o->pos[0] = (char *)files.v[i];
        Program *p = open_program(files.v[i]);
        int r = p ? one_file(cmd, o, p, argc, argv) : EXIT_USAGE;
        if (o->json) fputs(p ? "}" : "null}", stdout);
        if (r) bad++;
        if (r > worst) worst = r;
        heap_use(before);
        heap_free(heap);
    }
    if (o->json) fputs("]\n", stdout);
    else printf("%s: %d file%s, %d with problems\n", bad ? "failed" : "ok", files.n, files.n == 1 ? "" : "s", bad);
    return worst;
}

static const struct {
    const char *name, *options;
    int min, max; /* positional arguments, including FILE */
} commands[] = {
    {"check", " json strict ", 1, 1},
    {"fmt", " write check ", 1, 1},
    {"fix", " write ", 1, 1},
    {"test", " json cases seed cache ", 1, 1},
    {"prove", " json cache ", 1, 2},
    {"run", RUN_OPTIONS "args ", 1, 1},
    {"build", RUN_OPTIONS "output tests emit-c ", 1, 1},
    {"replay", " json allow-changed max-steps max-memory ", 2, 2},
    {"query", " ", 2, 3},
    {"edit", " node with delete before after expect-hash batch write ", 0, 1},
    {"rename", " write ", 3, 3},
    {"add", " write ", 1, 2},
    {"ast", " ", 1, 1},
    {"hash", " ", 1, 1},
    {"schema", " ", 1, 2},
    {"builtins", " ", 0, 0},
    {"call", " ", 2, 4},
    {"serve", " ", 1, 1},
    {"mcp", RUN_OPTIONS, 0, 0},
    {"lsp", " ", 0, 0},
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
    if (strcmp(cmd, "lsp-worker") == 0) return lsp_worker();
    if (security_mode() == SECURITY_UNKNOWN) return fail_usage("FACTORY_SECURITY is `default` or `advanced`, not `%s`", getenv("FACTORY_SECURITY"));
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
    if (strcmp(cmd, "lsp") == 0) return serve_lsp();
    if (strcmp(cmd, "mcp") == 0) return serve_mcp(argv + 2, argc - 2);
    if (strcmp(cmd, "explain") == 0) {
        if (!o.npos) diag_codes(&b);
        else if (!diag_explain(o.pos[0])) return fail_usage("there is no diagnostic `%s`", o.pos[0]);
        else buf_printf(&b, "%s\n", diag_explain(o.pos[0]));
        emit(&b);
        return r;
    }
    const char *path = o.pos[0];
    if (strcmp(cmd, "call") == 0) return cmd_call(path, o.pos[1], o.npos > 2 ? o.pos[2] : NULL, o.npos > 3 ? o.pos[3] : NULL);
    if (strcmp(cmd, "serve") == 0) return cmd_serve(path);
    if (strcmp(cmd, "edit") == 0) {
        if (o.batch) {
            Buf edits = {0};
            if (o.npos || o.node) return fail_usage("--batch names its files itself%s", "");
            if (strcmp(o.batch, "-") == 0) read_stdin(&edits);
            else if (!read_file(o.batch, &edits)) return fail_usage("cannot read `%s`", o.batch);
            r = cmd_batch(buf_str(&edits), edits.len, o.write, &b);
            buf_free(&edits);
            emit(&b);
            return r;
        }
        if (!o.npos) return fail_usage("edit needs FILE and --node, or --batch%s", "");
        int modes = (o.with != NULL) + (o.before != NULL) + (o.after != NULL) + o.delete;
        if (!o.node || modes != 1) return fail_usage("edit needs --node and one of --with, --before, --after, --delete%s", "");
        EditKind k = o.with ? EDIT_REPLACE : o.before ? EDIT_BEFORE : o.after ? EDIT_AFTER : EDIT_DELETE;
        r = cmd_edit(path, k, o.node, o.with ? o.with : o.before ? o.before : o.after ? o.after : "", o.expect_hash, o.write, &b);
        emit(&b);
        return r;
    }
    if (strcmp(cmd, "add") == 0) {
        r = cmd_add(path, o.npos > 1 ? o.pos[1] : NULL, o.write, &b);
        emit(&b);
        return r;
    }
    if (strcmp(cmd, "rename") == 0) {
        r = cmd_rename(path, o.pos[1], o.pos[2], o.write, &b);
        emit(&b);
        return r;
    }

    static const char *const whole[] = {"check", "test", "prove", "fmt", "fix"};
    for (int i = 0; i < 5; i++)
        if (strcmp(cmd, whole[i]) == 0 && is_folder(path)) return whole_folder(cmd, &o, argc, argv);
    Program *p = open_program(path);
    if (!p) return EXIT_USAGE;
    r = one_file(cmd, &o, p, argc, argv);
    host_free(&o.host);
    return r;
}

static int one_file(const char *cmd, Options *options, Program *p, int argc, char **argv) {
    Options o = *options;
    Buf b = {0};
    int r = EXIT_OK;
    if (strcmp(cmd, "check") == 0) return cmd_check(&o, p);
    if (strcmp(cmd, "fmt") == 0) return cmd_fmt(&o, p);
    if (strcmp(cmd, "fix") == 0) return cmd_fix(&o, p);
    if (strcmp(cmd, "run") == 0) r = cmd_run(&o, p);
    else if (strcmp(cmd, "replay") == 0) r = cmd_replay(&o, p);
    else if (strcmp(cmd, "build") == 0) {
        if (!ready(&o, p)) return EXIT_PROBLEMS;
        /* Everything after the file is passed on to the program, but for what concerns the build. */
        /* Whoever gets the program cannot look inside it, so say now what is in it. */
        Buf report = {0}, advanced = {0};
        if (security_mode() == SECURITY_ADVANCED) check_cves(p, true, &advanced);
        security_text(p, &report);
        fputs(buf_str(&report), stderr);
        buf_free(&report);
        buf_free(&advanced);
        r = cmd_build(p, o.output, o.tests, o.emit_c, argc - 2, argv + 2);
    }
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
    return r;
}

int main(int argc, char **argv) { return on_big_stack(real_main, argc, argv); }
