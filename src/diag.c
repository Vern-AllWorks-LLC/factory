/* Factory: diagnostics as data.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ast.h"
#include "query.h"

static const struct {
    const char *code, *explain;
} codes[] = {
    {"SYNTAX", "The source does not match the grammar. See docs/LANGUAGE.md."},
    {"MISSING_SEMICOLON", "Every statement, import, const and type declaration ends with `;`."},
    {"MISSING_SET", "Assignment is a statement of its own: `set name = value;`."},
    {"MISSING_TYPE", "`let` and `var` always state their type: `let name: Type = value;`."},
    {"NOT_CANONICAL", "The file differs from its canonical form. Run `factory fmt FILE --write`."},
    {"IMPORT_FAILED", "An import could not be loaded. Paths are relative to the importing file and must stay inside the root file's directory."},
    {"IMPORT_HASH", "The imported file's SHA-256 differs from the hash pinned in the import."},
    {"IMPORT_CYCLE", "Modules may not import each other in a cycle."},
    {"DUPLICATE_NAME", "Names are declared once. Shadowing is not allowed, so a name means one thing within a function."},
    {"UNKNOWN_NAME", "No local, constant, function or import has this name here."},
    {"UNKNOWN_TYPE", "No type has this name here."},
    {"UNKNOWN_FIELD", "The record or variant has no such field."},
    {"MISSING_FIELD", "Records and variants are built with every field named exactly once."},
    {"TYPE_MISMATCH", "The expression's type is not the type required here. There are no implicit conversions."},
    {"TYPE_UNKNOWN", "The type cannot be determined from context. Bind the expression with a typed `let`."},
    {"BAD_INSTANCE", "The generic cannot be used with these types, or its uses never stop needing new types."},
    {"BAD_PARALLEL", "Each task of a `parallel` block is `let name: Type = function(...);`. Tasks cannot see each other's results."},
    {"BAD_FOREIGN", "A foreign function is provided by the program that Factory is embedded in: `foreign fn name(host: Host, ...) -> Result<T, Text>;`."},
    {"BAD_TYPE", "The type is not allowed in this position."},
    {"INFINITE_TYPE", "No finite value of this type can exist, because every way to build it needs another one."},
    {"ARGUMENT_COUNT", "The call has the wrong number of arguments."},
    {"NO_METHODS", "Values have fields but no methods. Call a function with the value as an argument."},
    {"NOT_MUTABLE", "Only names introduced with `var` can be changed with `set`."},
    {"NOT_EXHAUSTIVE", "`match` has one arm per variant and no catch-all, so adding a variant flags every match."},
    {"DUPLICATE_ARM", "Each variant is matched exactly once."},
    {"MISSING_RETURN", "Every path through a function that returns a value must end in `return`."},
    {"UNREACHABLE", "Control never reaches this statement."},
    {"UNUSED_RESULT", "A call used as a statement must return Unit. Bind other results, or discard them with `let _: Type = ...;`."},
    {"BAD_TRY", "`try` unwraps Ok, or returns Err from the enclosing function, which must return a Result with the same error type."},
    {"BAD_BREAK", "`break` and `continue` are only valid inside a loop."},
    {"CAPABILITY_ESCAPE", "Capabilities are passed to functions as arguments. They cannot be stored, returned, or captured, so a signature always shows a function's effects."},
    {"IMPURE_CONTRACT", "Contracts, constants, refinements and tests cannot use capabilities."},
    {"BAD_CONST", "A constant may use literals, builtins and constants declared above it."},
    {"BAD_MAIN", "`main` takes an optional `args: List<Text>` and then capabilities, and returns Int."},
    {"CONTRACT_VIOLATED", "A call with literal arguments always breaks its contract."},
    {"NOT_SERIALIZABLE", "The type has no JSON form. Nested options, capabilities and Option<Unit> cannot be encoded."},
    {"UNUSED_NAME", "The name is never read. Remove it, or use `_`."},
    {"UNUSED_IMPORT", "The import is never used."},
    {"UNUSED_CAPABILITY", "The function asks for authority it does not use. Remove the parameter."},
    {"HARDCODED_SECRET", "A secret in the code is known to everyone who can read the code, and stays in its history. Read it with `env.get`."},
    {"INSECURE_URL", "http:// sends everything in the clear. Use https://."},
    {"SQL_INJECTION", "A text from elsewhere that becomes part of an SQL statement can change what it does. Pass it as a parameter of the statement."},
    {"HTML_INJECTION", "A text from elsewhere that becomes part of a page can add scripts to it. Pass it through `html.escape`."},
    {"URL_INJECTION", "A text from elsewhere that becomes part of a URL can change where it leads. Pass it through `url.encode`."},
    {"COMMAND_INJECTION", "A shell or interpreter runs its text as code. Run the program directly, or pass the text as an argument of its own after the code."},
    {"SECRET_IN_URL", "URLs are kept in logs, histories and proxies. Send secrets in a header."},
    {"SECRET_EXPOSED", "Output is often kept in logs. Do not print secrets."},
    {"WEAK_PASSWORD_HASH", "SHA-256 is made to be fast, and so is guessing. Passwords need a slow hash made for them, such as Argon2."},
    {"KNOWN_VULNERABILITY", "cve.org lists published vulnerabilities for this version of software that the program uses. Update it."},
    {"SCAN_INCOMPLETE", "The advanced security scan needs cve.org, and could not reach it or understand its answer. Nothing can be concluded from what is missing."},
    {"BAD_PATTERN", "The regular expression is malformed. Groups, |, *, +, ?, {2,5}, [a-z], ., ^, $, \\d, \\w, \\s, \\b and (?i) at the start are supported; lookaround and references to groups are not."},
    {"NEVER_SET", "The variable is never changed. Use `let`."},
    {"HOLE", "A hole stands for code not written yet. The program checks, and running the hole is a fault."},
};

const char *diag_explain(const char *code) {
    for (size_t i = 0; i < sizeof codes / sizeof *codes; i++)
        if (strcmp(codes[i].code, code) == 0) return codes[i].explain;
    return NULL;
}

void diag_codes(Buf *out) {
    for (size_t i = 0; i < sizeof codes / sizeof *codes; i++)
        buf_printf(out, "%-18s %s\n", codes[i].code, codes[i].explain);
}

Diag *diag(Module *m, Severity sev, const char *code, int start, int end, const char *fmt, ...) {
    Diag *d = arena(sizeof *d);
    Buf b = {0};
    char tmp[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    /* Truncation may split a character; keep the output valid UTF-8. */
    size_t n = strlen(tmp);
    while (n > 0 && utf8_count(tmp, n) < 0) n--;
    buf_putn(&b, tmp, n);
    d->message = arena_strn(buf_str(&b), b.len);
    buf_free(&b);
    if (m->prog->mute) {
        m->prog->muted_errors += sev == SEV_ERROR;
        return d;
    }
    d->sev = sev;
    d->code = code;
    d->mod = m;
    d->start = start < m->len ? start : m->len;
    d->end = end < d->start ? d->start : end > m->len ? m->len : end;
    Program *p = m->prog;
    keep_push(p->diags, d);
    if (sev == SEV_ERROR) p->errors++;
    else if (sev == SEV_WARNING) p->warnings++;
    else p->holes++;
    return d;
}

void diag_fix(Diag *d, FixKind kind, int start, int end, const char *text, const char *title) {
    Fix f = {title, kind, start, end, text};
    keep_push(d->fixes, f);
}

void line_col(const char *src, int len, int off, int *line, int *col) {
    int l = 1, bol = 0;
    if (off > len) off = len;
    for (int i = 0; i < off; i++)
        if (src[i] == '\n') l++, bol = i + 1;
    *line = l;
    *col = off - bol + 1;
}

static int by_position(const void *pa, const void *pb) {
    const Diag *a = *(Diag *const *)pa, *b = *(Diag *const *)pb;
    if (a->sev != b->sev) return a->sev < b->sev ? -1 : 1;
    if (a->mod != b->mod) return strcmp(a->mod->path, b->mod->path);
    if (a->start != b->start) return a->start < b->start ? -1 : 1;
    return strcmp(a->message, b->message);
}

static void sort_diags(Program *p) {
    if (p->diags.n > 1) qsort(p->diags.v, (size_t)p->diags.n, sizeof *p->diags.v, by_position);
}

static const char *sev_name(Severity s) {
    return s == SEV_ERROR ? "error" : s == SEV_WARNING ? "warning" : "hole";
}

static void some_json(Program *p, Buf *out, bool security) {
    sort_diags(p);
    buf_putc(out, '[');
    bool first = true;
    for (int i = 0; i < p->diags.n; i++) {
        Diag *d = p->diags.v[i];
        if (security && !d->cwe) continue;
        int l1, c1, l2, c2;
        line_col(d->mod->src, d->mod->len, d->start, &l1, &c1);
        line_col(d->mod->src, d->mod->len, d->end, &l2, &c2);
        if (!first) buf_putc(out, ',');
        first = false;
        buf_printf(out, "{\"severity\":\"%s\",\"code\":\"%s\",\"message\":", sev_name(d->sev), d->code);
        json_cstr(out, d->message);
        buf_puts(out, ",\"file\":");
        json_cstr(out, d->mod->path);
        const char *node = node_at(d->mod, d->start, d->end);
        if (node) {
            buf_puts(out, ",\"node\":");
            json_cstr(out, node);
        }
        if (d->cwe) buf_printf(out, ",\"category\":\"security\",\"cwe\":\"CWE-%d\"", d->cwe);
        buf_printf(out,
                   ",\"span\":{\"start\":%d,\"end\":%d,\"line\":%d,\"column\":%d,"
                   "\"end_line\":%d,\"end_column\":%d}",
                   d->start, d->end, l1, c1, l2, c2);
        if (d->expected) {
            buf_puts(out, ",\"expected\":");
            json_cstr(out, d->expected);
        }
        if (d->actual) {
            buf_puts(out, ",\"actual\":");
            json_cstr(out, d->actual);
        }
        if (d->sev == SEV_HOLE) {
            buf_puts(out, ",\"scope\":[");
            for (int j = 0; j < d->scope.n; j++) {
                buf_puts(out, j ? ",{\"name\":" : "{\"name\":");
                json_cstr(out, d->scope.v[j].name);
                buf_puts(out, ",\"type\":");
                json_cstr(out, type_name(d->scope.v[j].type));
                buf_putc(out, '}');
            }
            buf_putc(out, ']');
        }
        if (d->fixes.n) {
            buf_puts(out, ",\"fixes\":[");
            for (int j = 0; j < d->fixes.n; j++) {
                Fix *f = &d->fixes.v[j];
                buf_puts(out, j ? ",{\"title\":" : "{\"title\":");
                json_cstr(out, f->title);
                buf_printf(out, ",\"applicability\":\"%s\",\"start\":%d,\"end\":%d,\"text\":",
                           f->kind == FIX_MACHINE ? "machine" : "suggestion", f->start, f->end);
                json_cstr(out, f->text);
                buf_putc(out, '}');
            }
            buf_putc(out, ']');
        }
        buf_putc(out, '}');
    }
    buf_putc(out, ']');
}

void diags_json(Program *p, Buf *out) { some_json(p, out, false); }
void security_json(Program *p, Buf *out) { some_json(p, out, true); }

static void some_text(Program *p, Buf *out, bool security) {
    sort_diags(p);
    for (int i = 0; i < p->diags.n; i++) {
        Diag *d = p->diags.v[i];
        if (security && !d->cwe) continue;
        int line, col;
        line_col(d->mod->src, d->mod->len, d->start, &line, &col);
        buf_printf(out, "%s:%d:%d: %s[%s]: %s%s\n", d->mod->path, line, col, d->cwe ? "security" : sev_name(d->sev), d->code,
                   d->message, d->cwe ? arena_printf(" (CWE-%d)", d->cwe) : "");
        if (d->expected || d->actual)
            buf_printf(out, "    expected %s, found %s\n", d->expected ? d->expected : "-",
                       d->actual ? d->actual : "-");
        if (d->sev == SEV_HOLE && d->scope.n) {
            buf_puts(out, "    in scope:");
            for (int j = 0; j < d->scope.n; j++)
                buf_printf(out, "%s %s: %s", j ? "," : "", d->scope.v[j].name,
                           type_name(d->scope.v[j].type));
            buf_putc(out, '\n');
        }
        for (int j = 0; j < d->fixes.n; j++)
            buf_printf(out, "    fix (%s): %s\n",
                       d->fixes.v[j].kind == FIX_MACHINE ? "machine" : "suggestion",
                       d->fixes.v[j].title);
    }
}

void diags_text(Program *p, Buf *out) { some_text(p, out, false); }
void security_text(Program *p, Buf *out) { some_text(p, out, true); }
