/* Factory: the default scan for vulnerabilities.
 *
 * The language rules many out: memory errors, injection through hidden
 * effects, and paths that leave their folder. What is left is mostly text that
 * is put together into something another program will take apart. The scan
 * follows, within one function, which texts are safe for which purpose.
 *
 * It is a set of simple rules. It misses things, and it can be wrong: a comment
 * `// allow CODE: reason` above a statement or declaration settles that.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include "secure.h"

#include <stdlib.h>
#include <string.h>

#include "builtins.h"

SecurityMode security_mode(void) {
    const char *s = getenv("FACTORY_SECURITY");
    if (!s || !*s || strcmp(s, "default") == 0) return SECURITY_DEFAULT;
    return strcmp(s, "advanced") == 0 ? SECURITY_ADVANCED : SECURITY_UNKNOWN;
}

/* What a text can be put into without being taken for code. */
enum { SAFE_URL = 1, SAFE_HTML = 2, SAFE_SQL = 4, SAFE_ALL = 7 };

typedef struct {
    Module *m;
    Decl *d;
    Stmt *s;
    int *safe; /* for each local */
} Scan;

/* ---- words ---- */

static bool has_word(const char *s, const char *word) { /* ignoring case */
    size_t n = strlen(word);
    for (; *s; s++) {
        size_t i = 0;
        while (i < n && s[i] && (s[i] | 32) == (word[i] | 32)) i++;
        if (i == n) return true;
    }
    return false;
}

static bool ends_with(const char *s, const char *end) {
    size_t n = strlen(s), k = strlen(end);
    return n >= k && strcmp(s + n - k, end) == 0;
}

static bool starts(const char *s, const char *with) { return strncmp(s, with, strlen(with)) == 0; }

/* Whether a name says that it holds a secret, and not something about one. */
static bool secret_name(const char *name) {
    static const char *const words[] = {"password", "passwd", "passphrase", "secret", "api_key", "apikey", "private_key", "access_key", "auth_token", "access_token"};
    static const char *const about[] = {"_name", "_url", "_file", "_path", "_header", "_length", "_count", "_hash", "_id", "_policy", "_hint", "_kind"};
    if (!name) return false;
    for (size_t i = 0; i < sizeof about / sizeof *about; i++)
        if (ends_with(name, about[i])) return false;
    if (strcmp(name, "token") == 0 || ends_with(name, "_token")) return true;
    for (size_t i = 0; i < sizeof words / sizeof *words; i++)
        if (has_word(name, words[i])) return true;
    return false;
}

static int run_of(const char *s, bool (*ok)(char)) {
    int n = 0;
    while (s[n] && ok(s[n])) n++;
    return n;
}
static bool word_char(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'; }
static bool upper_char(char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }

/* The forms that well-known services give their keys. */
static const char *known_key(const char *s) {
    static const struct {
        const char *start;
        int more;
        const char *what;
    } keys[] = {{"AKIA", 16, "an AWS access key"}, {"ASIA", 16, "an AWS access key"}, {"ghp_", 30, "a GitHub token"},
                {"gho_", 30, "a GitHub token"}, {"ghs_", 30, "a GitHub token"}, {"github_pat_", 30, "a GitHub token"},
                {"glpat-", 16, "a GitLab token"}, {"sk-", 20, "a secret API key"}, {"sk_live_", 16, "a payment API key"},
                {"rk_live_", 16, "a payment API key"}, {"xoxb-", 16, "a Slack token"}, {"xoxp-", 16, "a Slack token"},
                {"AIza", 30, "a Google API key"}, {"npm_", 30, "an npm token"}, {"pypi-", 30, "a PyPI token"}};
    for (const char *at = s; *at; at++) {
        if (at > s && word_char(at[-1])) continue;
        for (size_t i = 0; i < sizeof keys / sizeof *keys; i++)
            if (starts(at, keys[i].start) && run_of(at + strlen(keys[i].start), word_char) >= keys[i].more) return keys[i].what;
    }
    const char *pem = strstr(s, "-----BEGIN ");
    if (pem && strstr(pem, "PRIVATE KEY")) return "a private key";
    /* name:password@host */
    const char *host = strstr(s, "://");
    if (host) {
        const char *at = strchr(host + 3, '@'), *colon = strchr(host + 3, ':'), *slash = strchr(host + 3, '/');
        if (at && colon && colon < at && colon + 1 < at && (!slash || at < slash)) return "a URL with a password";
    }
    return NULL;
}

bool is_interpreter(const char *program) {
    static const char *const names[] = {"sh", "bash", "dash", "zsh", "ksh", "fish", "cmd", "powershell", "pwsh", "python", "python3", "perl", "ruby", "node", "php", "osascript"};
    const char *base = program;
    for (const char *c = program; *c; c++)
        if (*c == '/' || *c == '\\') base = c + 1;
    size_t n = strlen(base);
    if (n > 4 && strcmp(base + n - 4, ".exe") == 0) n -= 4;
    for (size_t i = 0; i < sizeof names / sizeof *names; i++)
        if (strlen(names[i]) == n && strncmp(base, names[i], n) == 0) return true;
    return false;
}

/* ---- reporting ---- */

static bool allowed_by(Comments *c, const char *code) {
    for (int i = 0; c && i < c->n; i++) {
        const char *s = c->v[i];
        if (!starts(s, "allow ") || !starts(s + 6, code)) continue;
        s += 6 + strlen(code);
        if (*s != ':') continue;
        for (s++; *s == ' '; s++) {}
        if (*s) return true; /* a reason is what makes it a decision */
    }
    return false;
}

static Diag *found(Scan *c, Expr *e, const char *code, int cwe, const char *msg) {
    if (allowed_by(&c->d->comments, code) || (c->s && allowed_by(&c->s->comments, code))) return NULL;
    Diag *d = diag(c->m, SEV_WARNING, code, e->start, e->end, "%s", msg);
    d->cwe = cwe;
    c->m->prog->security++;
    return d;
}

/* ---- texts ---- */

static bool is_call(Expr *e, int id) { return e->kind == E_CALL && e->builtin && (int)e->builtin->id == id; }

/* The pieces of a text that is put together, in order. */
typedef VEC(Expr *) Parts;

static void take_apart(Expr *e, Parts *out) {
    if (e->kind == E_BINARY && e->op == OP_CONCAT) {
        take_apart(e->args[0], out);
        take_apart(e->args[1], out);
    } else if (is_call(e, B_TEXT_JOIN) && e->args[0]->kind == E_LIST) {
        for (int i = 0; i < e->args[0]->nargs; i++) {
            if (i) vec_push(*out, e->args[1]);
            take_apart(e->args[0]->args[i], out);
        }
    } else {
        vec_push(*out, e);
    }
}

static bool has_tag(const char *s) {
    for (; *s; s++)
        if (s[0] == '<' && ((s[1] >= 'a' && s[1] <= 'z') || (s[1] >= 'A' && s[1] <= 'Z') || (s[1] == '/' && ((s[2] | 32) >= 'a' && (s[2] | 32) <= 'z')))) return true;
    return false;
}

/* For which purposes a text cannot be taken for code. */
static int safe_for(Scan *c, Expr *e) {
    if (e->type && e->type->kind != TY_TEXT) return SAFE_ALL;
    switch (e->kind) {
    case E_TEXT: case E_CONST: return SAFE_ALL;
    case E_LOCAL: return c->safe[e->index];
    case E_BINARY: return safe_for(c, e->args[0]) & safe_for(c, e->args[1]);
    case E_CALL:
        if (!e->builtin) return SAFE_HTML; /* a function that builds HTML is looked at itself */
        switch (e->builtin->id) {
        case B_INT_TO_TEXT: case B_FLOAT_TO_TEXT: case B_FLOAT_FORMAT: case B_BOOL_TO_TEXT: case B_TEXT_SHA256:
        case B_BYTES_TO_BASE64: case B_URL_ENCODE: return SAFE_ALL;
        case B_HTML_ESCAPE: return SAFE_HTML;
        case B_TEXT_JOIN: {
            int s = safe_for(c, e->args[1]);
            if (e->args[0]->kind != E_LIST) return s & SAFE_HTML; /* lists of parts are not followed */
            for (int i = 0; i < e->args[0]->nargs; i++) s &= safe_for(c, e->args[0]->args[i]);
            return s;
        }
        case B_TEXT_LOWER: case B_TEXT_UPPER: case B_TEXT_TRIM: return safe_for(c, e->args[0]);
        default: return 0;
        }
    default: return 0;
    }
}

static bool mentions_secret(Expr *e) {
    bool held = e->type && (e->type->kind == TY_TEXT || e->type->kind == TY_BYTES); /* the number of a game is no credential */
    if (held && (e->kind == E_LOCAL || e->kind == E_FIELD || e->kind == E_CONST) && secret_name(e->name)) return true;
    if (e->kind == E_CALL && e->builtin && (e->builtin->id == B_TEXT_SHA256 || e->builtin->id == B_TEXT_LENGTH || e->builtin->id == B_BOOL_TO_TEXT)) return false;
    if (e->kind == E_CALL && !e->builtin) return false;
    if (e->type && e->type->kind != TY_TEXT && e->type->kind != TY_BYTES && e->kind != E_LIST) return false;
    for (int i = 0; i < e->nargs; i++)
        if (mentions_secret(e->args[i])) return true;
    return false;
}

static const char *wrap_in(Scan *c, Expr *e, const char *fn) {
    return arena_printf("%s(%.*s)", fn, e->end - e->start, c->m->src + e->start);
}

static const char *const sql_verbs[] = {"select ", "insert ", "update ", "delete ", "replace ", "drop ", "create ", "alter ", "with "};
static const char *const sql_words[] = {" from ", " into ", " set ", " table ", " values", " where ", " as "};

static void check_text(Scan *c, Expr *e) {
    Parts p = {0};
    take_apart(e, &p);
    if (p.n < 2) {
        free(p.v);
        return;
    }
    Expr *first = p.v[0];
    const char *head = first->kind == E_TEXT ? first->text : "";
    bool url = starts(head, "https://") || starts(head, "http://");
    bool verb = false, words = false, tags = false;
    while (*head == ' ' || *head == '\n') head++;
    for (size_t i = 0; i < sizeof sql_verbs / sizeof *sql_verbs; i++) {
        size_t k = 0;
        while (sql_verbs[i][k] && (head[k] | 32) == (sql_verbs[i][k] | 32)) k++;
        verb |= !sql_verbs[i][k];
    }
    for (int i = 0; i < p.n; i++) {
        if (p.v[i]->kind != E_TEXT) continue;
        tags |= has_tag(p.v[i]->text);
        for (size_t k = 0; k < sizeof sql_words / sizeof *sql_words; k++) words |= has_word(p.v[i]->text, sql_words[k]);
    }
    for (int i = 0; i < p.n; i++) {
        Expr *x = p.v[i];
        int safe = safe_for(c, x);
        if (verb && words && !(safe & SAFE_SQL)) {
            found(c, x, "SQL_INJECTION", 89, "this text becomes part of an SQL statement, where it can change what the statement does; pass it as a parameter");
        } else if (url && i > 0) {
            if (mentions_secret(x)) {
                found(c, x, "SECRET_IN_URL", 598, "URLs end up in logs and histories; send a secret in a header");
            } else if (!(safe & SAFE_URL)) {
                Diag *d = found(c, x, "URL_INJECTION", 74, "this text can change which address the URL leads to; encode it as one part of the URL");
                if (d) diag_fix(d, FIX_SUGGESTION, x->start, x->end, wrap_in(c, x, "url.encode"), "wrap it in `url.encode`");
            }
        } else if (tags && !url && !(safe & SAFE_HTML)) {
            Diag *d = found(c, x, "HTML_INJECTION", 79, "this text can add scripts to the page; escape it");
            if (d) diag_fix(d, FIX_SUGGESTION, x->start, x->end, wrap_in(c, x, "html.escape"), "wrap it in `html.escape`");
        }
    }
    free(p.v);
}

/* ---- walking ---- */

static void check_literal(Scan *c, Expr *e, const char *name) {
    const char *s = e->text, *kind = known_key(s);
    bool test = c->d->kind == D_TEST;
    if (kind) {
        found(c, e, "HARDCODED_SECRET", 798, arena_printf("this looks like %s; anyone who can read the code can use it. Take it from `env.get`", kind));
        return;
    }
    if (test) return;
    /* A text in capitals is more likely the name of a variable than its value. */
    if (name && secret_name(name) && e->text_len >= 8 && !strchr(s, ' ') && run_of(s, upper_char) < e->text_len) {
        found(c, e, "HARDCODED_SECRET", 798, arena_printf("`%s` is written in the code, where anyone who can read it can use it. Take it from `env.get`", name));
        return;
    }
    if (starts(s, "http://")) {
        static const char *const fine[] = {"localhost", "127.", "10.", "192.168.", "example.", "www.w3.org/", "schemas."};
        const char *host = s + 7;
        size_t n = strcspn(host, "/:?");
        bool local = n == 0;
        for (size_t i = 0; i < sizeof fine / sizeof *fine; i++) local |= starts(host, fine[i]);
        const char *copy = arena_strn(host, n);
        local |= ends_with(copy, ".local") || ends_with(copy, ".test") || ends_with(copy, ".example") || ends_with(copy, ".internal");
        if (local) return;
        Diag *d = found(c, e, "INSECURE_URL", 319, "anyone on the way can read and change what is sent without encryption; use https");
        if (d) diag_fix(d, FIX_SUGGESTION, e->start + 5, e->start + 5, "s", "use https"); /* after the quote and `http` */
    }
}

/* process.run with an interpreter: the text after its -c is code. */
static void check_command(Scan *c, Expr *list) {
    if (list->kind != E_LIST || list->nargs < 3 || list->args[0]->kind != E_TEXT || !is_interpreter(list->args[0]->text)) return;
    static const char *const flags[] = {"-c", "/c", "/C", "/k", "-e", "-E", "-r", "-Command", "-command", "-EncodedCommand"};
    for (int i = 1; i + 1 < list->nargs; i++) {
        if (list->args[i]->kind != E_TEXT) continue;
        bool flag = false;
        for (size_t k = 0; k < sizeof flags / sizeof *flags; k++) flag |= strcmp(list->args[i]->text, flags[k]) == 0;
        Expr *code = list->args[i + 1];
        if (!flag || safe_for(c, code) == SAFE_ALL) continue;
        found(c, code, "COMMAND_INJECTION", 78,
              arena_printf("`%s` runs this text as code, and part of it comes from elsewhere; run the program directly, or pass the text as a separate argument",
                           list->args[0]->text));
    }
}

static void check_expr(Scan *c, Expr *e, const char *name) {
    if (e->kind == E_TEXT) check_literal(c, e, name);
    bool joined = (e->kind == E_BINARY && e->op == OP_CONCAT) || (is_call(e, B_TEXT_JOIN) && e->args[0]->kind == E_LIST);
    if (joined) {
        check_text(c, e);
        /* Its pieces were looked at together; what is inside them was not. */
        Parts p = {0};
        take_apart(e, &p);
        for (int i = 0; i < p.n; i++) check_expr(c, p.v[i], NULL);
        free(p.v);
        return;
    }
    if (is_call(e, B_PROCESS_RUN)) check_command(c, e->args[1]);
    if (is_call(e, B_CONSOLE_PRINT) || is_call(e, B_CONSOLE_ERROR))
        if (mentions_secret(e->args[1]))
            found(c, e->args[1], "SECRET_EXPOSED", 532, "this prints a secret, and output is often kept in logs");
    if (is_call(e, B_TEXT_SHA256)) {
        Expr *a = e->args[0];
        if ((a->kind == E_LOCAL || a->kind == E_FIELD) && (has_word(a->name, "password") || has_word(a->name, "passphrase")))
            found(c, e, "WEAK_PASSWORD_HASH", 916, "SHA-256 is so fast that stolen password hashes can be guessed; leave passwords to a service or program made for them");
    }
    for (int i = 0; i < e->nargs; i++) check_expr(c, e->args[i], e->labels ? e->labels[i] : NULL);
}

static void check_block(Scan *c, Block *b);

/* First learn which locals always hold safe texts, then judge. */
static void learn_block(Scan *c, Block *b) {
    for (int i = 0; i < b->n; i++) {
        Stmt *s = b->v[i];
        if ((s->kind == S_LET || s->kind == S_VAR || s->kind == S_SET) && s->slot >= 0 && s->e)
            c->safe[s->slot] &= s->e->kind == E_TRY ? 0 : safe_for(c, s->e);
        if (s->kind == S_FOR && s->slot >= 0) c->safe[s->slot] = 0;
        learn_block(c, &s->body);
        learn_block(c, &s->els);
        for (int j = 0; j < s->arms.n; j++) {
            Arm *a = s->arms.v[j];
            for (int k = 0; k < a->nbinds; k++)
                if (a->slots[k] >= 0) c->safe[a->slots[k]] = 0;
            learn_block(c, &a->body);
        }
    }
}

static void check_block(Scan *c, Block *b) {
    Stmt *outer = c->s;
    for (int i = 0; i < b->n; i++) {
        Stmt *s = c->s = b->v[i];
        if (s->e) check_expr(c, s->e, s->kind == S_LET || s->kind == S_VAR || s->kind == S_SET ? s->name : NULL);
        check_block(c, &s->body);
        check_block(c, &s->els);
        for (int j = 0; j < s->arms.n; j++) check_block(c, &s->arms.v[j]->body);
    }
    c->s = outer;
}

void check_security(Program *p) {
    for (int i = 0; i < p->mods.n; i++) {
        Module *m = p->mods.v[i];
        if (m == p->prelude) continue;
        for (int j = 0; j < m->decls.n; j++) {
            Decl *d = m->decls.v[j];
            Scan c = {.m = m, .d = d};
            if (d->e) check_expr(&c, d->e, d->name);
            if (d->kind != D_FN && d->kind != D_TEST) continue;
            int n = d->nslots > d->params.n + 1 ? d->nslots : d->params.n + 1;
            c.safe = arena((size_t)n * sizeof *c.safe);
            for (int k = d->params.n; k < n; k++) c.safe[k] = SAFE_ALL; /* parameters come from anywhere */
            /* Again, because a loop can carry a text back to an earlier use. */
            learn_block(&c, &d->body);
            learn_block(&c, &d->body);
            check_block(&c, &d->body);
        }
    }
}
