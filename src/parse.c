/* Factory: lexer and recursive-descent parser.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include <errno.h>
#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ast.h"

/* Bounds nesting so that every later pass can recurse safely. */
#define MAX_NESTING 100

typedef enum {
    T_EOF, T_LOWER, T_UPPER, T_INT, T_FLOAT, T_TEXT,
    T_LPAREN, T_RPAREN, T_LBRACE, T_RBRACE, T_LBRACKET, T_RBRACKET,
    T_COMMA, T_SEMI, T_COLON, T_DOT, T_ARROW, T_FATARROW, T_ASSIGN,
    T_EQ, T_NE, T_LT, T_LE, T_GT, T_GE, T_PLUS, T_MINUS, T_CONCAT, T_STAR, T_SLASH, T_PERCENT,
    T_AND, T_OR, T_BANG,
    T_IMPORT, T_CONST, T_RECORD, T_ENUM, T_FN, T_REQUIRES, T_ENSURES, T_LET, T_VAR, T_IF, T_ELSE,
    T_WHILE, T_FOR, T_IN, T_MATCH, T_RETURN, T_EXPECT, T_BREAK, T_CONTINUE, T_TRY, T_HOLE,
    T_PARALLEL, T_INVARIANT, T_TRUE, T_FALSE, T_UNIT,
    T_BAD
} Tok;

static const struct {
    const char *word;
    Tok tok;
} keywords[] = {
    {"import", T_IMPORT}, {"const", T_CONST}, {"record", T_RECORD}, {"enum", T_ENUM}, {"fn", T_FN},
    {"requires", T_REQUIRES}, {"ensures", T_ENSURES}, {"let", T_LET}, {"var", T_VAR}, {"if", T_IF},
    {"else", T_ELSE}, {"while", T_WHILE}, {"for", T_FOR}, {"in", T_IN}, {"match", T_MATCH},
    {"return", T_RETURN}, {"expect", T_EXPECT}, {"break", T_BREAK}, {"continue", T_CONTINUE},
    {"try", T_TRY}, {"parallel", T_PARALLEL}, {"invariant", T_INVARIANT}, {"hole", T_HOLE}, {"true", T_TRUE}, {"false", T_FALSE}, {"unit", T_UNIT},
};

typedef struct {
    Tok kind;
    int start, end;
    const char *text; /* names (interned) and decoded text literals */
    int text_len;
    uint64_t ival;
    double fval;
} Token;

typedef struct {
    int start, end;
    bool trailing; /* code precedes it on the same line */
    const char *text;
} Comment;

typedef struct {
    Module *m;
    VEC(Token) toks;
    VEC(Comment) comments;
    int pos;         /* current token */
    int next_comment;
    int depth;
    jmp_buf bail;
    bool lex_failed;
    bool condition; /* in a contract or invariant */
} Parser;

/* ---- lexer ---- */

static bool is_lower(char c) { return (c >= 'a' && c <= 'z') || c == '_'; }
static bool is_upper(char c) { return c >= 'A' && c <= 'Z'; }
static bool is_digit(char c) { return c >= '0' && c <= '9'; }
static bool is_word(char c) { return is_lower(c) || is_upper(c) || is_digit(c); }

static void push(Parser *p, Tok k, int start, int end) {
    Token t = {.kind = k, .start = start, .end = end};
    vec_push(p->toks, t);
}

static Diag *lex_error(Parser *p, int start, int end, const char *msg) {
    p->lex_failed = true;
    push(p, T_BAD, start, end);
    return diag(p->m, SEV_ERROR, "SYNTAX", start, end, "%s", msg);
}

static int lex_text(Parser *p, int i) {
    const char *s = p->m->src;
    int n = p->m->len, start = i++;
    Buf b = {0};
    const char *err = NULL;
    while (i < n && s[i] != '"' && s[i] != '\n') {
        if (s[i] != '\\') {
            buf_putc(&b, s[i++]);
            continue;
        }
        if (++i >= n) break;
        char c = s[i++];
        switch (c) {
        case 'n': buf_putc(&b, '\n'); break;
        case 't': buf_putc(&b, '\t'); break;
        case 'r': buf_putc(&b, '\r'); break;
        case '"': case '\\': buf_putc(&b, c); break;
        case 'u': {
            uint32_t cp = 0;
            int digits = 0;
            if (i < n && s[i] == '{') {
                for (i++; i < n && digits < 7; i++, digits++) {
                    char h = s[i];
                    int v = is_digit(h) ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10
                            : h >= 'A' && h <= 'F' ? h - 'A' + 10 : -1;
                    if (v < 0) break;
                    cp = cp * 16 + (uint32_t)v;
                }
            }
            char enc[4];
            int k = digits > 0 && digits < 7 ? utf8_encode(cp, enc) : 0;
            if (!k || i >= n || s[i] != '}') err = "bad unicode escape; write it as \\u{1F600}";
            else {
                buf_putn(&b, enc, (size_t)k);
                i++;
            }
            break;
        }
        default: err = "unknown escape; use \\n \\t \\r \\\" \\\\ or \\u{...}";
        }
    }
    if (i >= n || s[i] != '"') err = "text literal is not closed on its line; use \\n for line breaks";
    else i++;
    if (err) lex_error(p, start, i, err);
    else {
        Token t = {.kind = T_TEXT, .start = start, .end = i, .text_len = (int)b.len};
        t.text = arena_strn(buf_str(&b), b.len);
        vec_push(p->toks, t);
    }
    buf_free(&b);
    return i;
}

/* 'text' as other languages write it. It is read as the text it means, so that
 * one habit gives one error for each place, and the rest is checked as well.
 * Returns where it ends, or 0 if it does not end on its line. */
static int lex_single_quoted(Parser *p, int start) {
    const char *s = p->m->src;
    int n = p->m->len, i = start + 1;
    Buf b = {0};
    buf_putc(&b, '"');
    for (; i < n && s[i] != '\'' && s[i] != '\n'; i++) {
        if (s[i] == '\\' && i + 1 < n && s[i + 1] != '\n') {
            if (s[++i] != '\'') buf_putc(&b, '\\');
        } else if (s[i] == '"') {
            buf_putc(&b, '\\');
        }
        buf_putc(&b, s[i]);
    }
    bool closed = i < n && s[i] == '\'';
    if (closed) {
        i++;
        buf_putc(&b, '"');
        Diag *d = diag(p->m, SEV_ERROR, "SYNTAX", start, i, "text literals use double quotes");
        diag_fix(d, FIX_MACHINE, start, i, arena_strn(buf_str(&b), b.len), "use double quotes");
        Token t = {.kind = T_TEXT, .start = start, .end = i, .text_len = i - start - 2};
        t.text = arena_strn(s + start + 1, (size_t)t.text_len);
        vec_push(p->toks, t);
    }
    buf_free(&b);
    return closed ? i : 0;
}

static int lex_number(Parser *p, int i) {
    const char *s = p->m->src;
    int n = p->m->len, start = i;
    bool is_float = false;
    while (i < n && (is_digit(s[i]) || s[i] == '_')) i++;
    if (i + 1 < n && s[i] == '.' && is_digit(s[i + 1])) {
        is_float = true;
        for (i++; i < n && (is_digit(s[i]) || s[i] == '_');) i++;
        if (i < n && s[i] == 'e') {
            int j = i + 1;
            if (j < n && (s[j] == '-' || s[j] == '+')) j++;
            if (j < n && is_digit(s[j]))
                for (i = j; i < n && is_digit(s[i]);) i++;
        }
    }
    if (i < n && is_word(s[i])) {
        while (i < n && is_word(s[i])) i++;
        lex_error(p, start, i, "malformed number; write 42 or 1.5e9");
        return i;
    }
    Buf digits = {0};
    for (int j = start; j < i; j++)
        if (s[j] != '_') buf_putc(&digits, s[j]);
    Token t = {.kind = is_float ? T_FLOAT : T_INT, .start = start, .end = i};
    bool ok = true;
    if (is_float) {
        t.fval = strtod(buf_str(&digits), NULL);
        ok = isfinite(t.fval);
    } else {
        errno = 0;
        t.ival = strtoull(buf_str(&digits), NULL, 10);
        ok = errno == 0 && t.ival <= (uint64_t)INT64_MAX + 1;
    }
    buf_free(&digits);
    if (ok) vec_push(p->toks, t);
    else lex_error(p, start, i, "number is out of range");
    return i;
}

static void lex(Parser *p) {
    static const struct {
        const char *s;
        Tok k;
    } puncts[] = {
        {"->", T_ARROW}, {"=>", T_FATARROW}, {"==", T_EQ}, {"!=", T_NE}, {"<=", T_LE}, {">=", T_GE},
        {"++", T_CONCAT}, {"&&", T_AND}, {"||", T_OR}, {"(", T_LPAREN}, {")", T_RPAREN},
        {"{", T_LBRACE}, {"}", T_RBRACE}, {"[", T_LBRACKET}, {"]", T_RBRACKET}, {",", T_COMMA},
        {";", T_SEMI}, {":", T_COLON}, {".", T_DOT}, {"=", T_ASSIGN}, {"<", T_LT}, {">", T_GT},
        {"+", T_PLUS}, {"-", T_MINUS}, {"*", T_STAR}, {"/", T_SLASH}, {"%", T_PERCENT}, {"!", T_BANG},
    };
    const char *s = p->m->src;
    int n = p->m->len, i = 0;
    bool code_on_line = false;
    while (i < n) {
        char c = s[i];
        if (c == '\n') {
            code_on_line = false;
            i++;
        } else if (c == ' ' || c == '\t' || c == '\r') {
            i++;
        } else if (c == '/' && i + 1 < n && s[i + 1] == '/') {
            int start = i;
            while (i < n && s[i] != '\n') i++;
            int from = start + 2, to = i;
            if (from < to && s[from] == ' ') from++;
            while (to > from && (s[to - 1] == ' ' || s[to - 1] == '\t' || s[to - 1] == '\r')) to--;
            Comment cm = {start, i, code_on_line, arena_strn(s + from, (size_t)(to - from))};
            vec_push(p->comments, cm);
        } else {
            code_on_line = true;
            if (is_digit(c)) {
                i = lex_number(p, i);
            } else if (c == '"') {
                i = lex_text(p, i);
            } else if (is_lower(c) || is_upper(c)) {
                int start = i;
                while (i < n && is_word(s[i])) i++;
                Token t = {.kind = is_upper(c) ? T_UPPER : T_LOWER, .start = start, .end = i};
                t.text = intern(s + start, (size_t)(i - start));
                for (size_t k = 0; k < sizeof keywords / sizeof *keywords; k++)
                    if (strcmp(keywords[k].word, t.text) == 0) t.kind = keywords[k].tok;
                vec_push(p->toks, t);
            } else {
                size_t k = 0, count = sizeof puncts / sizeof *puncts;
                for (; k < count; k++) {
                    size_t len = strlen(puncts[k].s);
                    if ((size_t)(n - i) >= len && memcmp(s + i, puncts[k].s, len) == 0) break;
                }
                if (k < count) {
                    int len = (int)strlen(puncts[k].s);
                    push(p, puncts[k].k, i, i + len);
                    i += len;
                } else {
                    int end = c == '\'' ? lex_single_quoted(p, i) : 0;
                    if (end) {
                        i = end;
                        continue;
                    }
                    uint32_t cp;
                    int len = utf8_decode((const unsigned char *)s + i, (size_t)(n - i), &cp);
                    lex_error(p, i, i + (len ? len : 1),
                              c == '\'' ? "text literals use double quotes" : "unexpected character");
                    i += len ? len : 1;
                }
            }
        }
    }
    push(p, T_EOF, n, n);
}

/* ---- token helpers ---- */

static Token *cur(Parser *p) { return &p->toks.v[p->pos]; }
static Token *peek(Parser *p, int k) {
    int i = p->pos + k;
    return &p->toks.v[i < p->toks.n ? i : p->toks.n - 1];
}
static Token *prev(Parser *p) { return &p->toks.v[p->pos > 0 ? p->pos - 1 : 0]; }

static Token *advance(Parser *p) {
    Token *t = cur(p);
    if (t->kind != T_EOF) p->pos++;
    return t;
}

static bool at(Parser *p, Tok k) { return cur(p)->kind == k; }
static bool at_word(Parser *p, const char *w) {
    return at(p, T_LOWER) && strcmp(cur(p)->text, w) == 0;
}

static bool accept(Parser *p, Tok k) {
    if (!at(p, k)) return false;
    p->pos++;
    return true;
}

static const char *describe(Parser *p, Token *t) {
    if (t->kind == T_EOF) return "end of file";
    int n = t->end - t->start;
    return arena_printf("`%.*s`%s", n > 40 ? 40 : n, p->m->src + t->start,
                        t->kind >= T_IMPORT && t->kind <= T_UNIT ? " (a reserved word)" : "");
}

static NORETURN void bail(Parser *p) { longjmp(p->bail, 1); }

static NORETURN void fail(Parser *p, const char *wanted) {
    Token *t = cur(p);
    /* The lexer already reported bad tokens. */
    if (t->kind >= T_IMPORT && t->kind <= T_UNIT && strncmp(wanted, "a name", 6) == 0)
        diag(p->m, SEV_ERROR, "SYNTAX", t->start, t->end, "%s cannot be a name; choose another", describe(p, t));
    else if (t->kind != T_BAD)
        diag(p->m, SEV_ERROR, "SYNTAX", t->start, t->end, "expected %s, found %s", wanted,
             describe(p, t));
    bail(p);
}

static Token *need(Parser *p, Tok k, const char *wanted) {
    if (!at(p, k)) fail(p, wanted);
    return advance(p);
}

/* A name or path in quotes. What follows a zero in it would be lost, unseen. */
static Token *need_quoted(Parser *p, const char *wanted) {
    Token *t = need(p, T_TEXT, wanted);
    if (memchr(t->text, 0, (size_t)t->text_len))
        diag(p->m, SEV_ERROR, "SYNTAX", t->start, t->end, "%s cannot contain `\\u{0}`", wanted);
    return t;
}

static void need_semi(Parser *p) {
    if (accept(p, T_SEMI)) return;
    Token *t = cur(p);
    if (t->kind == T_BAD) bail(p);
    int e = prev(p)->end;
    Diag *d = diag(p->m, SEV_ERROR, "MISSING_SEMICOLON", e, e, "expected `;`, found %s", describe(p, t));
    int l1, l2, c;
    line_col(p->m->src, p->m->len, e, &l1, &c);
    line_col(p->m->src, p->m->len, t->start, &l2, &c);
    /* A new line or a closing brace makes the author's intent clear. */
    if (l1 == l2 && t->kind != T_RBRACE && t->kind != T_EOF) bail(p);
    diag_fix(d, FIX_MACHINE, e, e, ";", "insert `;`");
}

static void enter(Parser *p) {
    if (++p->depth > MAX_NESTING) {
        Token *t = cur(p);
        diag(p->m, SEV_ERROR, "SYNTAX", t->start, t->end,
             "nesting is deeper than %d levels; split this into functions", MAX_NESTING);
        bail(p);
    }
}
static void leave(Parser *p) { p->depth--; }

/* A name after `.` or in a contextual position, where reserved words are harmless. */
static Token *member_name(Parser *p) {
    Token *t = cur(p);
    if (t->kind == T_LOWER || (t->kind >= T_IMPORT && t->kind <= T_UNIT)) return advance(p);
    fail(p, "a name");
}

/* ---- comments ---- */

static void take_comments_before(Parser *p, Comments *out, int off) {
    while (p->next_comment < p->comments.n && p->comments.v[p->next_comment].start < off)
        keep_push(*out, p->comments.v[p->next_comment++].text);
}

static void take_leading(Parser *p, Comments *out) { take_comments_before(p, out, cur(p)->start); }

/* Comments inside the construct just parsed, and one trailing on its last line. */
static void take_trailing(Parser *p, Comments *out) {
    int end = prev(p)->end;
    take_comments_before(p, out, end);
    if (p->next_comment < p->comments.n) {
        Comment *c = &p->comments.v[p->next_comment];
        if (c->trailing && c->start < cur(p)->start && !memchr(p->m->src + end, '\n', (size_t)(c->start - end)))
            take_comments_before(p, out, c->start + 1);
    }
}

/* ---- types ---- */

static TypeExpr *parse_type(Parser *p) {
    enter(p);
    TypeExpr *t = arena(sizeof *t);
    t->start = cur(p)->start;
    if (at(p, T_LOWER) && peek(p, 1)->kind == T_DOT) {
        t->mod = advance(p)->text;
        advance(p);
    }
    Token *name = cur(p);
    if (name->kind == T_LOWER) {
        advance(p); /* reported by the checker, which knows the likely intent */
    } else {
        name = need(p, T_UPPER, "a type");
    }
    t->name = name->text;
    t->name_start = name->start;
    t->name_end = name->end;
    if (accept(p, T_LT)) {
        do {
            if (t->nargs == 2) fail(p, "`>`");
            t->args[t->nargs++] = parse_type(p);
        } while (accept(p, T_COMMA));
        need(p, T_GT, "`>`");
    }
    t->end = prev(p)->end;
    leave(p);
    return t;
}

/* ---- expressions ---- */

static Expr *parse_expr(Parser *p);

static Expr *new_expr(ExprKind k, int start) {
    Expr *e = arena(sizeof *e);
    e->kind = k;
    e->start = start;
    e->index = -1;
    return e;
}

static void parse_args(Parser *p, Expr *e, Tok close, const char *close_name) {
    VEC(Expr *) args = {0};
    VEC(const char *) labels = {0};
    while (!at(p, close)) {
        const char *label = NULL;
        if (close == T_RPAREN && peek(p, 1)->kind == T_COLON &&
            (at(p, T_LOWER) || (cur(p)->kind >= T_IMPORT && cur(p)->kind <= T_UNIT))) {
            label = advance(p)->text;
            advance(p);
        }
        keep_push(labels, label);
        keep_push(args, parse_expr(p));
        if (!accept(p, T_COMMA)) break;
    }
    need(p, close, close_name);
    e->args = args.v;
    e->labels = labels.v;
    e->nargs = args.n;
    e->has_parens = true;
}

static Expr *parse_construct(Parser *p, int start, const char *mod) {
    Expr *e = new_expr(E_CONSTRUCT, start);
    Token *t = need(p, T_UPPER, "a type name");
    e->mod = mod;
    e->name = t->text;
    e->name_start = t->start;
    e->name_end = t->end;
    if (at(p, T_DOT) && peek(p, 1)->kind == T_UPPER) {
        advance(p);
        e->variant = advance(p)->text;
    } else if (at(p, T_DOT) && peek(p, 1)->kind == T_LOWER && strcmp(peek(p, 1)->text, "from") == 0) {
        advance(p);
        advance(p);
        e->kind = E_REFINE_FROM;
        if (!at(p, T_LPAREN)) fail(p, "`(`");
    }
    if (accept(p, T_LPAREN)) {
        parse_args(p, e, T_RPAREN, "`,` or `)`");
    } else if (at(p, T_LBRACE) && peek(p, 1)->kind == T_LOWER && peek(p, 2)->kind == T_COLON) {
        diag(p->m, SEV_ERROR, "SYNTAX", cur(p)->start, cur(p)->end,
             "records are built with parentheses: %s(%s: ...)", e->name, peek(p, 1)->text);
        bail(p);
    }
    e->end = prev(p)->end;
    return e;
}

static Expr *parse_primary(Parser *p) {
    Token *t = cur(p);
    Expr *e;
    /* `forall i: ...` and `forall (i: Int) ...`, but not a function called exists. */
    if ((at_word(p, "forall") || at_word(p, "exists")) &&
        (peek(p, 1)->kind == T_LOWER || (peek(p, 1)->kind == T_LPAREN && peek(p, 2)->kind == T_LOWER && peek(p, 3)->kind == T_COLON))) {
        diag(p->m, SEV_ERROR, "SYNTAX", t->start, t->end,
             "conditions cannot say something about every item; leave it out, or call a function that goes through the list and returns a Bool, which is checked when it runs but not proved");
        bail(p);
    }
    switch (t->kind) {
    case T_INT:
        advance(p);
        if (t->ival > INT64_MAX) {
            diag(p->m, SEV_ERROR, "SYNTAX", t->start, t->end, "number is out of range for Int");
            t->ival = 0;
        }
        e = new_expr(E_INT, t->start);
        e->ival = (int64_t)t->ival;
        break;
    case T_FLOAT:
        advance(p);
        e = new_expr(E_FLOAT, t->start);
        e->fval = t->fval;
        break;
    case T_TRUE:
    case T_FALSE:
        advance(p);
        e = new_expr(E_BOOL, t->start);
        e->ival = t->kind == T_TRUE;
        break;
    case T_UNIT:
        advance(p);
        e = new_expr(E_UNIT, t->start);
        break;
    case T_TEXT:
        advance(p);
        e = new_expr(E_TEXT, t->start);
        e->text = t->text;
        e->text_len = t->text_len;
        break;
    case T_HOLE:
        advance(p);
        e = new_expr(E_HOLE, t->start);
        if (at(p, T_TEXT)) {
            Token *d = advance(p);
            e->text = d->text;
            e->text_len = d->text_len;
        }
        break;
    case T_LBRACKET:
        advance(p);
        e = new_expr(E_LIST, t->start);
        parse_args(p, e, T_RBRACKET, "`,` or `]`");
        break;
    case T_LPAREN:
        advance(p);
        e = parse_expr(p);
        need(p, T_RPAREN, "`)`");
        e->has_parens = true;
        /* Keep the inner span: a node is the expression, not its parentheses. */
        return e;
    case T_UPPER: return parse_construct(p, t->start, NULL);
    case T_LOWER: {
        advance(p);
        if (at(p, T_DOT) && peek(p, 1)->kind == T_UPPER) {
            advance(p);
            return parse_construct(p, t->start, t->text);
        }
        const char *mod = NULL;
        Token *name = t;
        Tok k1 = peek(p, 1)->kind;
        if (at(p, T_DOT) && peek(p, 2)->kind == T_LPAREN &&
            (k1 == T_LOWER || (k1 >= T_IMPORT && k1 <= T_UNIT))) {
            advance(p);
            mod = t->text;
            name = member_name(p);
        }
        e = new_expr(at(p, T_LPAREN) ? E_CALL : E_NAME, t->start);
        e->mod = mod;
        e->name = name->text;
        e->name_start = name->start;
        e->name_end = name->end;
        if (accept(p, T_LPAREN)) parse_args(p, e, T_RPAREN, "`,` or `)`");
        break;
    }
    case T_IF:
    case T_MATCH:
        if (p->condition) {
            diag(p->m, SEV_ERROR, "SYNTAX", t->start, t->end,
                 "a condition cannot contain %s; compare, as in `result == None`, or use `option.or(result, 0)`", describe(p, t));
            bail(p);
        }
        diag(p->m, SEV_ERROR, "SYNTAX", t->start, t->end,
             "%s gives a value only right after `return` or the `=` of `let`, `var` and `set`; `let` its value first", describe(p, t));
        bail(p);
    default: fail(p, "an expression");
    }
    e->end = prev(p)->end;
    return e;
}

/* What stands in for the methods that other languages have. */
const char *method_hint(const char *name) {
    static const struct {
        const char *names, *hint;
    } hints[] = {
        {" is_err is_ok ", "use `result.is_ok(x)`, or take the value apart with `match`"},
        {" is_some is_none ", "compare it, as in `x == None`, or take the value apart with `match`"},
        {" unwrap unwrap_or expect get_or_else ", "use `match`, `option.or(x, fallback)`, `result.or(x, fallback)`, or `let y: T = try x;`"},
        {" len length size count ", "use `text.length(x)`, `list.length(x)` or `map.length(x)`"},
        {" push append add ", "values do not change; write `set xs = list.push(xs, item);`"},
        {" to_string to_text str string ", "use `int.to_text(x)`, `float.to_text(x)` or `json.encode(x)`"},
        {" iter map filter ", "use a `for` loop that builds a list with `list.push`"},
    };
    const char *word = arena_printf(" %s ", name);
    for (size_t i = 0; i < sizeof hints / sizeof *hints; i++)
        if (strstr(hints[i].names, word)) return hints[i].hint;
    return "call a function with the value as an argument, as in `text.trim(x)`";
}

static Expr *parse_postfix(Parser *p) {
    Expr *e = parse_primary(p);
    int start = e->start;
    while (at(p, T_DOT)) {
        advance(p);
        Token *f = member_name(p);
        if (at(p, T_LPAREN)) {
            diag(p->m, SEV_ERROR, "NO_METHODS", f->start, f->end,
                 "values have no methods; %s", method_hint(f->text));
            bail(p);
        }
        Expr *g = new_expr(E_FIELD, start);
        g->name = f->text;
        g->name_start = f->start;
        g->name_end = f->end;
        g->args = arena(sizeof *g->args);
        g->args[0] = e;
        g->nargs = 1;
        g->end = f->end;
        e = g;
        /* Field chains recurse in later passes, so they count as nesting. */
        enter(p);
    }
    if (at(p, T_LBRACKET)) {
        diag(p->m, SEV_ERROR, "SYNTAX", cur(p)->start, cur(p)->end,
             "there is no index operator; use list.at(xs, i) or list.get(xs, i)");
        bail(p);
    }
    for (Expr *f = e; f->kind == E_FIELD && !f->has_parens; f = f->args[0]) leave(p);
    return e;
}

static Expr *new_op(Op op, Expr *a, Expr *b, int start, int end) {
    Expr *e = new_expr(b ? E_BINARY : E_UNARY, start);
    e->op = op;
    e->args = arena(2 * sizeof *e->args);
    e->args[0] = a;
    e->args[1] = b;
    e->nargs = b ? 2 : 1;
    e->end = end;
    return e;
}

static Expr *parse_unary(Parser *p) {
    Token *t = cur(p);
    if (t->kind == T_MINUS && (peek(p, 1)->kind == T_INT || peek(p, 1)->kind == T_FLOAT)) {
        advance(p);
        Token *num = advance(p);
        Expr *e = new_expr(num->kind == T_INT ? E_INT : E_FLOAT, t->start);
        e->ival = (int64_t)(0 - num->ival);
        e->fval = -num->fval;
        e->end = num->end;
        return e;
    }
    if (t->kind == T_MINUS || t->kind == T_BANG) {
        advance(p);
        enter(p);
        Expr *a = parse_unary(p);
        leave(p);
        return new_op(t->kind == T_MINUS ? OP_NEG : OP_NOT, a, NULL, t->start, prev(p)->end);
    }
    return parse_postfix(p);
}

static int binary_op(Tok k, Op *op) {
    switch (k) {
    case T_OR: *op = OP_OR; return 1;
    case T_AND: *op = OP_AND; return 1;
    case T_EQ: *op = OP_EQ; return 2;
    case T_NE: *op = OP_NE; return 2;
    case T_LT: *op = OP_LT; return 2;
    case T_LE: *op = OP_LE; return 2;
    case T_GT: *op = OP_GT; return 2;
    case T_GE: *op = OP_GE; return 2;
    case T_PLUS: *op = OP_ADD; return 3;
    case T_MINUS: *op = OP_SUB; return 3;
    case T_CONCAT: *op = OP_CONCAT; return 3;
    case T_STAR: *op = OP_MUL; return 4;
    case T_SLASH: *op = OP_DIV; return 4;
    case T_PERCENT: *op = OP_REM; return 4;
    default: return 0;
    }
}

static Expr *parse_binary(Parser *p, int min_level) {
    int start = cur(p)->start, chain = 0;
    Expr *left = parse_unary(p);
    for (;;) {
        Op op;
        Token *t = cur(p);
        int level = binary_op(t->kind, &op);
        if (!level || level < min_level) break;
        if (level == 1 && left->kind == E_BINARY && !left->has_parens &&
            (left->op == OP_AND || left->op == OP_OR) && left->op != op) {
            diag(p->m, SEV_ERROR, "SYNTAX", t->start, t->end,
                 "mixing `&&` and `||` needs parentheses");
            bail(p);
        }
        /* a ==> b, which would otherwise look like a chain of comparisons */
        if (t->kind == T_EQ && peek(p, 1)->kind == T_GT && peek(p, 1)->start == t->end) {
            diag(p->m, SEV_ERROR, "SYNTAX", t->start, peek(p, 1)->end, "there is no operator for \"implies\"; write `!(a) || (b)` instead of `a ==> b`");
            bail(p);
        }
        if (level == 2 && left->kind == E_BINARY && !left->has_parens && left->op >= OP_EQ &&
            left->op <= OP_GE) {
            diag(p->m, SEV_ERROR, "SYNTAX", t->start, t->end,
                 "comparisons do not chain; join them with `&&`");
            bail(p);
        }
        advance(p);
        enter(p); /* left-deep chains recurse in later passes */
        chain++;
        Expr *right = parse_binary(p, level + 1);
        left = new_op(op, left, right, start, prev(p)->end);
        left->name_start = t->start; /* the operator, for fixes that replace it */
        left->name_end = t->end;
    }
    p->depth -= chain;
    return left;
}

static Expr *parse_expr(Parser *p) {
    if (at(p, T_PARALLEL)) {
        diag(p->m, SEV_ERROR, "BAD_PARALLEL", cur(p)->start, cur(p)->end,
             "`parallel` must be the whole right-hand side of `let`, `var` or `set`");
        bail(p);
    }
    if (at(p, T_TRY)) {
        diag(p->m, SEV_ERROR, "BAD_TRY", cur(p)->start, cur(p)->end,
             "`try` must be the whole right-hand side of `let`, `var` or `set`, or a whole statement");
        bail(p);
    }
    enter(p);
    Expr *e = parse_binary(p, 1);
    leave(p);
    return e;
}

/* within(clock, milliseconds), straight after `parallel` */
static Expr *parse_within(Parser *p) {
    if (!at_word(p, "within") || peek(p, 1)->kind != T_LPAREN) return NULL;
    Expr *e = new_expr(E_WITHIN, advance(p)->start);
    advance(p);
    parse_args(p, e, T_RPAREN, "`,` or `)`");
    e->end = prev(p)->end;
    if (e->nargs != 2) {
        diag(p->m, SEV_ERROR, "BAD_PARALLEL", e->start, e->end, "a deadline is `within(clock, milliseconds)`");
        bail(p);
    }
    return e;
}

/* The right-hand side of a statement, where `try` is allowed. */
static Expr *parse_rhs(Parser *p) {
    if (at(p, T_PARALLEL)) {
        Expr *e = new_expr(E_PARALLEL, advance(p)->start);
        e->args = arena(3 * sizeof *e->args);
        e->args[2] = parse_within(p);
        e->nargs = e->args[2] ? 3 : 2;
        e->args[0] = parse_expr(p);
        need(p, T_FOR, "`for name in list`");
        Token *t = need(p, T_LOWER, "a name in lower_snake_case");
        e->name = t->text;
        e->name_start = t->start;
        e->name_end = t->end;
        need(p, T_IN, "`in`");
        e->args[1] = parse_expr(p);
        e->end = prev(p)->end;
        return e;
    }
    if (!at(p, T_TRY)) return parse_expr(p);
    Expr *e = new_expr(E_TRY, advance(p)->start);
    e->args = arena(sizeof *e->args);
    e->args[0] = parse_expr(p);
    e->nargs = 1;
    e->end = prev(p)->end;
    return e;
}

/* ---- statements ---- */

static void parse_block(Parser *p, Block *b);

static void need_ident(Parser *p, Stmt *s) {
    Token *t = need(p, T_LOWER, "a name in lower_snake_case");
    s->name = t->text;
    s->name_start = t->start;
    s->name_end = t->end;
}

static void parse_value(Parser *p, Stmt *host, Block *b);
static Stmt *parse_choice(Parser *p, Stmt *host, Stmt *s);
static void parse_match(Parser *p, Stmt *s, Stmt *host);
static Stmt *parse_simple(Parser *p);

static Expr *parse_primary(Parser *p);

/* `Some(x)` or `Shape.Circle(radius)` */
static void parse_variant(Parser *p, Arm *a) {
    if (at(p, T_LOWER) && peek(p, 1)->kind == T_DOT) {
        a->mod = advance(p)->text;
        advance(p);
    }
    if (at(p, T_FLOAT) || at(p, T_MINUS) || at(p, T_TRUE) || at(p, T_FALSE)) {
        diag(p->m, SEV_ERROR, "SYNTAX", cur(p)->start, cur(p)->end,
             "`match` is for enums, `Option`, `Result`, `Text` and `Int`; use `if` for other values");
        bail(p);
    }
    if (!at(p, T_UPPER)) fail(p, "a variant pattern such as `Some(x)` or `Shape.Circle(radius)`");
    Token *t = advance(p);
    a->name_start = t->start;
    a->name_end = t->end;
    a->variant = t->text;
    if (accept(p, T_DOT)) {
        a->type_name = a->variant;
        a->variant = need(p, T_UPPER, "a variant name")->text;
    }
    if (accept(p, T_LPAREN)) {
        VEC(const char *) binds = {0};
        VEC(int) places = {0};
        while (!at(p, T_RPAREN)) {
            keep_push(places, cur(p)->start);
            keep_push(binds, need(p, T_LOWER, "a name or `_` for each field")->text);
            if (!accept(p, T_COMMA)) break;
        }
        need(p, T_RPAREN, "`,` or `)`");
        a->binds = binds.v;
        a->bind_at = places.v;
        a->nbinds = binds.n;
        a->slots = arena(((size_t)binds.n + 1) * sizeof *a->slots);
    }
}

/* One branch, which is number `index`. */
static Arm *parse_arm(Parser *p, Stmt *host, int index) {
    Arm *a = arena(sizeof *a);
    take_leading(p, &a->comments);
    a->start = a->name_start = cur(p)->start;
    bool minus = at(p, T_MINUS) && peek(p, 1)->kind == T_INT;
    if (at_word(p, "_")) {
        a->other = true;
        a->variant = "other";
        advance(p);
    } else if (at(p, T_TEXT) || at(p, T_INT) || minus) {
        /* A text or number. The checker knows whether that is what is matched. */
        if (minus) advance(p);
        a->is = parse_primary(p);
        a->is->start = a->start;
        if (minus) a->is->ival = -a->is->ival;
        a->variant = arena_printf("is%d", index);
    } else {
        parse_variant(p, a);
    }
    if (a->is || a->other) a->name_end = prev(p)->end;
    a->end = prev(p)->end;
    need(p, T_FATARROW, "`=>`");
    if (host) {
        parse_value(p, host, &a->body);
        if (!accept(p, T_COMMA) && !at(p, T_RBRACE) && prev(p)->kind != T_RBRACE) fail(p, "`,` or `}`");
        take_trailing(p, &a->comments);
        return a;
    }
    if ((cur(p)->kind >= T_RETURN && cur(p)->kind <= T_CONTINUE) || at_word(p, "set")) {
        /* `=> return x,` can only mean one thing. */
        int start = cur(p)->start;
        a->body.start = start;
        keep_push(a->body, parse_simple(p));
        int end = a->body.end = prev(p)->end;
        bool ended = accept(p, T_SEMI) || accept(p, T_COMMA);
        Diag *d = diag(p->m, SEV_ERROR, "SYNTAX", start, end, "a branch is a block of statements, also when it is short: `=> { return x; }`");
        diag_fix(d, FIX_MACHINE, start, ended ? prev(p)->end : end, arena_printf("{ %.*s; }", end - start, p->m->src + start), "put it in braces");
        accept(p, T_COMMA);
        return a;
    }
    if (!at(p, T_LBRACE) && !at(p, T_BAD)) {
        diag(p->m, SEV_ERROR, "SYNTAX", cur(p)->start, cur(p)->end,
             "this `match` is a statement, so a branch is a block; for a value, write `return match x { ... };` or `let y: T = match x { ... };`");
        bail(p);
    }
    parse_block(p, &a->body);
    accept(p, T_COMMA);
    return a;
}

static Stmt *parse_stmt(Parser *p);

static void parse_invariants(Parser *p, Contracts *out) {
    while (at(p, T_INVARIANT)) {
        Contract c = {0};
        c.start = advance(p)->start;
        p->condition = true;
        c.e = parse_expr(p);
        p->condition = false;
        c.end = prev(p)->end;
        keep_push(*out, c);
    }
}

static void parse_measure(Parser *p, Measure *out) {
    if (!at_word(p, "decreases")) return;
    advance(p);
    do {
        if (out->n == MAX_MEASURE) fail(p, "at most three measures");
        keep_push(*out, parse_expr(p));
    } while (accept(p, T_COMMA));
}

/* The value of one branch: `x`, or a block that leaves instead of giving one.
 * `host` is the statement that wants it. */
static void parse_value(Parser *p, Stmt *host, Block *b) {
    bool braces = at(p, T_LBRACE);
    Tok next = peek(p, 1)->kind;
    bool word = peek(p, 1)->kind == T_LOWER && strcmp(peek(p, 1)->text, "set") == 0 && peek(p, 2)->kind == T_LOWER;
    if (braces && (word || next == T_RBRACE || (next >= T_LET && next <= T_IF) || (next >= T_WHILE && next <= T_CONTINUE && next != T_IN) || next == T_PARALLEL)) {
        parse_block(p, b);
        return;
    }
    if (braces) advance(p);
    b->start = cur(p)->start;
    Stmt *leaf = arena(sizeof *leaf);
    take_leading(p, &leaf->comments);
    leaf->start = cur(p)->start;
    leaf->kind = host->kind == S_RETURN ? S_RETURN : S_SET;
    leaf->as_value = true;
    leaf->name = host->name;
    leaf->name_start = host->name_start;
    leaf->name_end = host->name_end;
    if (at(p, T_IF) || at(p, T_MATCH)) {
        diag(p->m, SEV_ERROR, "SYNTAX", cur(p)->start, cur(p)->end,
             "%s inside a branch that gives a value is too much for one statement; move it to a function, or `let` its value first", describe(p, cur(p)));
        bail(p);
    }
    leaf->e = host->kind == S_RETURN ? parse_expr(p) : parse_rhs(p);
    leaf->end = b->end = prev(p)->end;
    keep_push(*b, leaf);
    if (!braces) return;
    if (at(p, T_SEMI)) {
        Diag *d = diag(p->m, SEV_ERROR, "SYNTAX", cur(p)->start, cur(p)->end, "a branch that gives a value has no `;`");
        diag_fix(d, FIX_MACHINE, cur(p)->start, cur(p)->end, "", "remove it");
        advance(p);
    }
    take_leading(p, &b->tail);
    need(p, T_RBRACE, "`}`, since a branch gives one value,");
}

static void parse_match(Parser *p, Stmt *s, Stmt *host);
static void parse_if(Parser *p, Stmt *s, Stmt *host);

/* `if` or `match` where a value is wanted, as the statement that it stands for. */
static Stmt *parse_choice(Parser *p, Stmt *host, Stmt *s) {
    s->start = s->start ? s->start : cur(p)->start;
    if (advance(p)->kind == T_IF) parse_if(p, s, host);
    else parse_match(p, s, host);
    s->as_value = true;
    s->end = prev(p)->end;
    return s;
}

static void parse_match(Parser *p, Stmt *s, Stmt *host) {
    s->kind = S_MATCH;
    s->e = parse_expr(p);
    need(p, T_LBRACE, "`{`");
    enter(p);
    while (!at(p, T_RBRACE)) {
        Arm *a = parse_arm(p, host, s->arms.n);
        keep_push(s->arms, a);
    }
    leave(p);
    /* Comments after the last arm stay with the match. */
    take_leading(p, &s->comments);
    advance(p);
}

static void parse_if(Parser *p, Stmt *s, Stmt *host) {
    s->kind = S_IF;
    s->e = parse_expr(p);
    if (host) {
        if (!at(p, T_LBRACE)) fail(p, "`{`");
        parse_value(p, host, &s->body);
        if (!at(p, T_ELSE)) {
            diag(p->m, SEV_ERROR, "SYNTAX", s->e->start, prev(p)->end, "an `if` that gives a value needs an `else`");
            bail(p);
        }
    } else {
        parse_block(p, &s->body);
    }
    if (!accept(p, T_ELSE)) return;
    s->has_else = true;
    if (at(p, T_IF)) {
        enter(p);
        Stmt *inner = arena(sizeof *inner);
        inner->start = advance(p)->start;
        s->els.start = inner->start;
        parse_if(p, inner, host);
        inner->as_value = host != NULL;
        inner->end = s->els.end = prev(p)->end;
        keep_push(s->els, inner);
        leave(p);
    } else if (host) {
        if (!at(p, T_LBRACE)) fail(p, "`{`");
        parse_value(p, host, &s->els);
    } else {
        parse_block(p, &s->els);
    }
}

static Stmt *parse_stmt_body(Parser *p, bool ends);
static Stmt *parse_stmt(Parser *p) { return parse_stmt_body(p, true); }
/* A statement whose `;` is left to the caller. */
static Stmt *parse_simple(Parser *p) { return parse_stmt_body(p, false); }

/* Whether the first branch of the `match` here is an expression. */
static bool bare_value(Parser *p) {
    int i = 1;
    while (peek(p, i)->kind != T_FATARROW && peek(p, i)->kind != T_SEMI && peek(p, i)->kind != T_EOF) i++;
    if (peek(p, i)->kind != T_FATARROW) return false;
    Token *t = peek(p, i + 1);
    bool word = t->kind == T_LOWER && strcmp(t->text, "set") == 0 && peek(p, i + 2)->kind == T_LOWER;
    return !word && t->kind != T_LBRACE && t->kind != T_BAD && t->kind != T_EOF && !(t->kind >= T_RETURN && t->kind <= T_CONTINUE);
}

static Stmt *parse_stmt_body(Parser *p, bool ends) {
    Stmt *s = arena(sizeof *s);
    take_leading(p, &s->comments);
    Token *t = cur(p);
    s->start = t->start;
    bool semi = true;
    switch (t->kind) {
    case T_LET:
    case T_VAR:
        advance(p);
        s->kind = t->kind == T_LET ? S_LET : S_VAR;
        if (at_word(p, "mut") && peek(p, 1)->kind == T_LOWER) {
            Diag *d = diag(p->m, SEV_ERROR, "SYNTAX", t->start, cur(p)->end, "a variable that changes is declared with `var`");
            diag_fix(d, FIX_MACHINE, t->start, cur(p)->end, "var", "use `var`");
            s->kind = S_VAR;
            advance(p);
        }
        need_ident(p, s);
        if (accept(p, T_COLON)) s->te = parse_type(p);
        need(p, T_ASSIGN, "`=`");
        if (at(p, T_IF) || at(p, T_MATCH)) {
            s->body.start = cur(p)->start;
            keep_push(s->body, parse_choice(p, s, arena(sizeof(Stmt))));
            s->body.end = prev(p)->end;
        } else {
            s->e = parse_rhs(p);
        }
        break;
    case T_IF:
        advance(p);
        parse_if(p, s, NULL);
        semi = false;
        break;
    case T_WHILE:
        advance(p);
        s->kind = S_WHILE;
        s->e = parse_expr(p);
        parse_invariants(p, &s->invariants);
        parse_measure(p, &s->measure);
        parse_block(p, &s->body);
        semi = false;
        break;
    case T_FOR:
        advance(p);
        s->kind = S_FOR;
        need_ident(p, s);
        need(p, T_IN, "`in`");
        s->e = parse_expr(p);
        parse_invariants(p, &s->invariants);
        if (at_word(p, "decreases")) {
            diag(p->m, SEV_ERROR, "SYNTAX", cur(p)->start, cur(p)->end, "a `for` loop always ends, so it has no measure");
            bail(p);
        }
        parse_block(p, &s->body);
        semi = false;
        break;
    case T_PARALLEL:
        advance(p);
        s->kind = S_PARALLEL;
        s->e = parse_within(p);
        parse_block(p, &s->body);
        semi = false;
        break;
    case T_MATCH:
        if (bare_value(p)) {
            /* A `match` that gives a value to nobody, as a last expression does in other languages. */
            Stmt host = {.kind = S_RETURN};
            Diag *d = diag(p->m, SEV_ERROR, "SYNTAX", t->start, t->end, "a `match` that gives a value is written `return match ...;` or `let x: T = match ...;`");
            parse_choice(p, &host, s);
            diag_fix(d, at(p, T_RBRACE) || at(p, T_SEMI) ? FIX_MACHINE : FIX_SUGGESTION, t->start, t->start, "return ", "return its value");
            break;
        }
        advance(p);
        parse_match(p, s, NULL);
        semi = false;
        break;
    case T_RETURN:
        advance(p);
        s->kind = S_RETURN;
        if (at(p, T_SEMI)) {
            Diag *d = diag(p->m, SEV_ERROR, "SYNTAX", t->start, t->end,
                           "`return` always has a value; write `return unit;`");
            diag_fix(d, FIX_MACHINE, t->end, t->end, " unit", "return unit");
            s->e = new_expr(E_UNIT, t->end);
            s->e->end = t->end;
        } else if (at(p, T_IF) || at(p, T_MATCH)) {
            Stmt host = *s;
            parse_choice(p, &host, s);
        } else {
            s->e = parse_expr(p);
        }
        break;
    case T_EXPECT:
        advance(p);
        s->kind = S_EXPECT;
        s->e = parse_expr(p);
        break;
    case T_BREAK:
    case T_CONTINUE:
        advance(p);
        s->kind = t->kind == T_BREAK ? S_BREAK : S_CONTINUE;
        break;
    default:
        if (at_word(p, "set") && peek(p, 1)->kind == T_LOWER) {
            advance(p);
            s->kind = S_SET;
            need_ident(p, s);
            if (at(p, T_DOT)) {
                diag(p->m, SEV_ERROR, "SYNTAX", cur(p)->start, cur(p)->end,
                     "fields cannot be changed; set the variable to a new record");
                bail(p);
            }
            need(p, T_ASSIGN, "`=`");
            if (at(p, T_IF) || at(p, T_MATCH)) {
                Stmt host = *s;
                parse_choice(p, &host, s);
            } else {
                s->e = parse_rhs(p);
            }
            break;
        }
        s->kind = S_EXPR;
        s->e = parse_rhs(p);
        if (at(p, T_ASSIGN)) {
            Diag *d = diag(p->m, SEV_ERROR, "MISSING_SET", s->start, cur(p)->end,
                           "assignment is written `set name = value;`");
            if (s->e->kind != E_NAME) bail(p);
            diag_fix(d, FIX_MACHINE, s->start, s->start, "set ", "insert `set`");
            s->kind = S_SET;
            s->name = s->e->name;
            s->name_start = s->e->start;
            s->name_end = s->e->end;
            advance(p);
            s->e = parse_rhs(p);
        }
    }
    if (semi && ends) need_semi(p);
    s->end = prev(p)->end;
    take_trailing(p, &s->comments);
    return s;
}

static void parse_block(Parser *p, Block *b) {
    enter(p);
    if ((cur(p)->kind >= T_LET && cur(p)->kind <= T_IF) || (cur(p)->kind >= T_RETURN && cur(p)->kind <= T_CONTINUE) || at_word(p, "set")) {
        diag(p->m, SEV_ERROR, "SYNTAX", cur(p)->start, cur(p)->end, "expected `{`, found %s; a body is always in braces, also when it is one statement",
             describe(p, cur(p)));
        bail(p);
    }
    b->start = need(p, T_LBRACE, "`{`")->start;
    while (!at(p, T_RBRACE)) {
        if (at(p, T_EOF)) fail(p, "`}`");
        keep_push(*b, parse_stmt(p));
    }
    take_leading(p, &b->tail);
    b->end = advance(p)->end;
    leave(p);
}

/* ---- declarations ---- */

static void parse_params(Parser *p, Params *out, Tok close, const char *close_name) {
    while (!at(p, close)) {
        Param f = {0};
        take_leading(p, &f.comments);
        Token *t = need(p, T_LOWER, "a name in lower_snake_case");
        f.name = t->text;
        f.start = t->start;
        need(p, T_COLON, "`:` and a type");
        f.te = parse_type(p);
        f.end = prev(p)->end;
        bool more = accept(p, T_COMMA);
        take_trailing(p, &f.comments);
        keep_push(*out, f);
        if (!more) break;
    }
    need(p, close, close_name);
}

static void parse_contracts(Parser *p, Decl *d) {
    while (at(p, T_REQUIRES) || at(p, T_ENSURES)) {
        Contract c = {0};
        c.ensures = at(p, T_ENSURES);
        c.start = advance(p)->start;
        p->condition = true;
        c.e = parse_expr(p);
        p->condition = false;
        c.end = prev(p)->end;
        keep_push(d->contracts, c);
    }
}

static void decl_name(Parser *p, Decl *d, Tok k, const char *wanted) {
    Token *t = need(p, k, wanted);
    d->name = t->text;
    d->name_start = t->start;
    d->name_end = t->end;
    if (!accept(p, T_LT)) return;
    do {
        if (d->tparams.n == 4) fail(p, "at most four type parameters");
        keep_push(d->tparams, need(p, T_UPPER, "a type parameter such as T")->text);
    } while (accept(p, T_COMMA));
    need(p, T_GT, "`>`");
}

static void parse_decl(Parser *p) {
    Decl *d = arena(sizeof *d);
    d->mod = p->m;
    take_leading(p, &d->comments);
    d->start = cur(p)->start;
    if (at_word(p, "foreign") && peek(p, 1)->kind == T_FN) {
        advance(p);
        d->foreign = true;
    }
    if (accept(p, T_FN)) {
        d->kind = D_FN;
        decl_name(p, d, T_LOWER, "a function name in lower_snake_case");
        need(p, T_LPAREN, "`(`");
        parse_params(p, &d->params, T_RPAREN, "`,` or `)`");
        if (!at(p, T_ARROW)) fail(p, "`->` and a result type (use `-> Unit` for none)");
        advance(p);
        d->te = parse_type(p);
        parse_contracts(p, d);
        parse_measure(p, &d->measure);
        if (d->foreign) need_semi(p);
        else parse_block(p, &d->body);
    } else if (at_word(p, "test") && peek(p, 1)->kind == T_TEXT) {
        advance(p);
        d->kind = D_TEST;
        Token *t = need_quoted(p, "a test name");
        d->name = intern(t->text, (size_t)t->text_len);
        d->name_start = t->start;
        d->name_end = t->end;
        if (accept(p, T_LPAREN)) parse_params(p, &d->params, T_RPAREN, "`,` or `)`");
        parse_contracts(p, d);
        parse_block(p, &d->body);
    } else if (accept(p, T_RECORD)) {
        d->kind = D_RECORD;
        decl_name(p, d, T_UPPER, "a type name in UpperCamelCase");
        need(p, T_LBRACE, "`{`");
        parse_params(p, &d->params, T_RBRACE, "`,` or `}`");
    } else if (accept(p, T_ENUM)) {
        d->kind = D_ENUM;
        decl_name(p, d, T_UPPER, "a type name in UpperCamelCase");
        need(p, T_LBRACE, "`{`");
        while (!at(p, T_RBRACE)) {
            Variant v = {0};
            take_leading(p, &v.comments);
            Token *t = need(p, T_UPPER, "a variant name in UpperCamelCase");
            v.name = t->text;
            v.start = t->start;
            if (accept(p, T_LPAREN)) parse_params(p, &v.fields, T_RPAREN, "`,` or `)`");
            v.end = prev(p)->end;
            bool more = accept(p, T_COMMA);
            take_trailing(p, &v.comments);
            keep_push(d->variants, v);
            if (!more) break;
        }
        need(p, T_RBRACE, "`,` or `}`");
    } else if (at_word(p, "type")) {
        advance(p);
        d->kind = D_REFINE;
        decl_name(p, d, T_UPPER, "a type name in UpperCamelCase");
        need(p, T_ASSIGN, "`=`");
        d->te = parse_type(p);
        if (!at_word(p, "where")) fail(p, "`where` and a condition on `value`");
        advance(p);
        d->e = parse_expr(p);
        need_semi(p);
    } else if (accept(p, T_CONST)) {
        d->kind = D_CONST;
        decl_name(p, d, T_LOWER, "a constant name in lower_snake_case");
        if (d->tparams.n) fail(p, "no type parameters on a constant");
        need(p, T_COLON, "`:` and a type");
        d->te = parse_type(p);
        need(p, T_ASSIGN, "`=`");
        d->e = parse_expr(p);
        need_semi(p);
    } else if (at(p, T_IMPORT)) {
        diag(p->m, SEV_ERROR, "SYNTAX", cur(p)->start, cur(p)->end,
             "imports come before all other declarations");
        bail(p);
    } else {
        fail(p, "a declaration (fn, record, enum, type, const or test)");
    }
    d->end = prev(p)->end;
    take_trailing(p, &d->comments);
    keep_push(p->m->decls, d);
}

static void parse_import(Parser *p) {
    Import im = {0};
    take_leading(p, &im.comments);
    im.start = advance(p)->start;
    im.alias = need(p, T_LOWER, "a module alias")->text;
    if (!at_word(p, "from")) fail(p, "`from` and a path");
    advance(p);
    im.path = need_quoted(p, "a path in quotes")->text;
    im.hash_start = im.hash_end = prev(p)->end;
    if (at_word(p, "hash")) {
        advance(p);
        im.hash = need_quoted(p, "a hash in quotes")->text;
        im.hash_end = prev(p)->end;
    }
    need_semi(p);
    im.end = prev(p)->end;
    take_trailing(p, &im.comments);
    keep_push(p->m->imports, im);
}

static bool starts_decl(Parser *p) {
    switch (cur(p)->kind) {
    case T_FN: case T_RECORD: case T_ENUM: case T_CONST: return true;
    case T_LOWER:
        return (at_word(p, "foreign") && peek(p, 1)->kind == T_FN) || (at_word(p, "test") && peek(p, 1)->kind == T_TEXT) ||
               (at_word(p, "type") && peek(p, 1)->kind == T_UPPER);
    default: return false;
    }
}

/* Skip to the next declaration at the start of a line. */
static void synchronize(Parser *p) {
    while (!at(p, T_EOF)) {
        int s = cur(p)->start;
        if (starts_decl(p) && (s == 0 || p->m->src[s - 1] == '\n')) return;
        advance(p);
    }
}

static void init_parser(Parser *p, Module *m) {
    memset(p, 0, sizeof *p);
    p->m = m;
    lex(p);
}

void parse_module(Module *m) {
    static _Thread_local Parser parser;
    Parser *p = &parser;
    int before = m->prog->errors;
    if (utf8_count(m->src, (size_t)m->len) < 0) {
        diag(m, SEV_ERROR, "SYNTAX", 0, 0, "the file is not valid UTF-8");
        m->broken = true;
        return;
    }
    init_parser(p, m);
    if (setjmp(p->bail)) {
        p->condition = false;
        m->broken = true;
        p->depth = 0;
        if (!at(p, T_EOF)) advance(p);
        synchronize(p);
    }
    while (at(p, T_IMPORT) && m->decls.n == 0) parse_import(p);
    while (!at(p, T_EOF)) parse_decl(p);
    take_comments_before(p, &m->tail, m->len + 1);
    m->parsed_ok = m->prog->errors == before;
    free(p->toks.v);
    free(p->comments.v);
}

Expr *parse_expr_fragment(const char *src) {
    static _Thread_local Parser parser;
    Parser *p = &parser;
    Program *prog = arena(sizeof *prog);
    Module *m = arena(sizeof *m);
    m->prog = prog;
    m->path = "<fragment>";
    m->src = src;
    m->len = (int)strlen(src);
    if (utf8_count(m->src, (size_t)m->len) < 0) return NULL;
    init_parser(p, m);
    Expr *volatile e = NULL;
    if (setjmp(p->bail) == 0) {
        Expr *x = parse_rhs(p);
        if (at(p, T_EOF)) e = x;
    }
    if (prog->errors) e = NULL;
    free(p->toks.v);
    free(p->comments.v);
    return e;
}
