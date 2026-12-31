/* Factory: the canonical formatter. Layout depends only on the syntax tree,
 * so formatting is idempotent.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include <string.h>

#include "ast.h"

#define WIDTH 100

static const char *const op_text[] = {"||", "&&", "==", "!=", "<", "<=", ">", ">=",
                                      "+", "-", "++", "*", "/", "%", "-", "!"};
static const int op_level[] = {1, 1, 2, 2, 2, 2, 2, 2, 3, 3, 3, 4, 4, 4, 5, 5};

void fmt_text_literal(Buf *b, const char *s, size_t n) {
    buf_putc(b, '"');
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\') buf_printf(b, "\\%c", c);
        else if (c == '\n') buf_puts(b, "\\n");
        else if (c == '\t') buf_puts(b, "\\t");
        else if (c == '\r') buf_puts(b, "\\r");
        else if (c < 0x20 || c == 0x7f) buf_printf(b, "\\u{%x}", c);
        else buf_putc(b, (char)c);
    }
    buf_putc(b, '"');
}

void fmt_type(Buf *b, TypeExpr *t) {
    if (t->mod) buf_printf(b, "%s.", t->mod);
    buf_puts(b, t->name);
    for (int i = 0; i < t->nargs; i++) {
        buf_puts(b, i ? ", " : "<");
        fmt_type(b, t->args[i]);
    }
    if (t->nargs) buf_putc(b, '>');
}

static bool operand_needs_parens(Expr *parent, Expr *child, bool right) {
    if (child->kind != E_BINARY) return false;
    if (parent->kind != E_BINARY) return true;
    int p = op_level[parent->op], c = op_level[child->op];
    if (c != p) return c < p;
    return right || p == 2 || (p == 1 && parent->op != child->op);
}

static int column(Buf *b) {
    size_t i = b->len;
    while (i > 0 && b->p[i - 1] != '\n') i--;
    int64_t n = utf8_count(b->p ? b->p + i : "", b->len - i);
    return n < 0 ? (int)(b->len - i) : (int)n;
}

/* indent < 0 means flat. `tail` is how many characters must follow on the line. */
static void emit(Buf *b, Expr *e, int indent, int tail);

static void emit_operand(Buf *b, Expr *parent, Expr *child, bool right, int indent, int tail) {
    bool parens = operand_needs_parens(parent, child, right) ||
                  (parent->kind == E_FIELD && child->kind == E_UNARY);
    if (parens) buf_putc(b, '(');
    emit(b, child, indent, tail + parens);
    if (parens) buf_putc(b, ')');
}

static void emit_args(Buf *b, Expr *e, int indent) {
    for (int i = 0; i < e->nargs; i++) {
        if (indent >= 0) buf_indent(b, indent + 1);
        else if (i) buf_puts(b, ", ");
        if (e->labels[i]) buf_printf(b, "%s: ", e->labels[i]);
        emit(b, e->args[i], indent >= 0 ? indent + 1 : -1, 1);
        if (indent >= 0) buf_puts(b, ",\n");
    }
}

static void emit(Buf *b, Expr *e, int indent, int tail) {
    if (indent >= 0) {
        Buf flat = {0};
        emit(&flat, e, -1, 0);
        if (column(b) + (int)utf8_count(buf_str(&flat), flat.len) + tail <= WIDTH) {
            buf_putn(b, flat.p, flat.len);
            buf_free(&flat);
            return;
        }
        buf_free(&flat);
    }
    switch (e->kind) {
    case E_INT: buf_printf(b, "%lld", (long long)e->ival); break;
    case E_FLOAT: format_float(b, e->fval); break;
    case E_BOOL: buf_puts(b, e->ival ? "true" : "false"); break;
    case E_UNIT: buf_puts(b, "unit"); break;
    case E_TEXT: fmt_text_literal(b, e->text, (size_t)e->text_len); break;
    case E_HOLE:
        buf_puts(b, "hole");
        if (e->text) {
            buf_putc(b, ' ');
            fmt_text_literal(b, e->text, (size_t)e->text_len);
        }
        break;
    case E_NAME: case E_LOCAL: case E_CONST:
        if (e->mod) buf_printf(b, "%s.", e->mod);
        buf_puts(b, e->name);
        break;
    case E_FIELD:
        emit_operand(b, e, e->args[0], false, indent, tail);
        buf_printf(b, ".%s", e->name);
        break;
    case E_TRY:
        buf_puts(b, "try ");
        emit(b, e->args[0], indent, tail);
        break;
    case E_PARALLEL:
        buf_puts(b, "parallel ");
        if (e->nargs == 3) {
            emit(b, e->args[2], -1, 0);
            buf_putc(b, ' ');
        }
        emit(b, e->args[0], indent, 5);
        buf_printf(b, " for %s in ", e->name);
        emit(b, e->args[1], indent, tail);
        break;
    case E_WITHIN:
        buf_puts(b, "within(");
        emit(b, e->args[0], -1, 0);
        buf_puts(b, ", ");
        emit(b, e->args[1], -1, 0);
        buf_putc(b, ')');
        break;
    case E_UNARY:
        buf_puts(b, op_text[e->op]);
        emit_operand(b, e, e->args[0], false, indent, tail);
        break;
    case E_BINARY:
        emit_operand(b, e, e->args[0], false, indent, 0);
        buf_printf(b, " %s ", op_text[e->op]);
        emit_operand(b, e, e->args[1], true, indent, tail);
        break;
    case E_LIST: case E_CALL: case E_CONSTRUCT: case E_RECORD: case E_VARIANT: case E_REFINE:
    case E_REFINE_FROM: {
        bool list = e->kind == E_LIST;
        if (!list) {
            if (e->mod) buf_printf(b, "%s.", e->mod);
            buf_puts(b, e->name);
            if (e->variant) buf_printf(b, ".%s", e->variant);
            if (e->kind == E_REFINE_FROM) buf_puts(b, ".from");
            /* A construction without fields is written without parentheses. */
            if (e->kind != E_CALL && e->nargs == 0) break;
        }
        buf_putc(b, list ? '[' : '(');
        if (e->nargs) {
            if (indent >= 0) buf_putc(b, '\n');
            emit_args(b, e, indent);
            if (indent >= 0) buf_indent(b, indent);
        }
        buf_putc(b, list ? ']' : ')');
        break;
    }
    }
}

void fmt_expr(Buf *b, Expr *e) { emit(b, e, -1, 0); }

static void put_comments(Buf *b, Comments *c, int indent, bool on) {
    for (int i = 0; on && i < c->n; i++) {
        buf_indent(b, indent);
        buf_puts(b, c->v[i][0] ? "// " : "//");
        buf_printf(b, "%s\n", c->v[i]);
    }
}

static void fmt_block(Buf *b, Block *blk, int indent, bool comments);

static void fmt_measure(Buf *b, Measure *m, int indent) {
    if (!m->n) return;
    buf_putc(b, '\n');
    buf_indent(b, indent);
    buf_puts(b, "decreases ");
    for (int i = 0; i < m->n; i++) {
        if (i) buf_puts(b, ", ");
        emit(b, m->v[i], -1, 0);
    }
}

static void fmt_tparams(Buf *b, Decl *d) {
    for (int i = 0; i < d->tparams.n; i++) buf_printf(b, "%s%s", i ? ", " : "<", d->tparams.v[i]);
    if (d->tparams.n) buf_putc(b, '>');
}

static void fmt_stmt(Buf *b, Stmt *s, int indent, bool comments);

static void fmt_if(Buf *b, Stmt *s, int indent, bool comments) {
    buf_puts(b, "if ");
    emit(b, s->e, indent, 2);
    buf_putc(b, ' ');
    fmt_block(b, &s->body, indent, comments);
    if (!s->has_else) return;
    buf_puts(b, " else ");
    if (s->els.n == 1 && s->els.v[0]->kind == S_IF && s->els.v[0]->comments.n == 0 &&
        s->els.tail.n == 0)
        fmt_if(b, s->els.v[0], indent, comments);
    else
        fmt_block(b, &s->els, indent, comments);
}

static void fmt_stmt(Buf *b, Stmt *s, int indent, bool comments) {
    put_comments(b, &s->comments, indent, comments);
    buf_indent(b, indent);
    switch (s->kind) {
    case S_LET: case S_VAR:
        buf_printf(b, "%s %s", s->kind == S_LET ? "let" : "var", s->name);
        if (s->te) {
            buf_puts(b, ": ");
            fmt_type(b, s->te);
        }
        buf_puts(b, " = ");
        emit(b, s->e, indent, 1);
        break;
    case S_SET:
        buf_printf(b, "set %s = ", s->name);
        emit(b, s->e, indent, 1);
        break;
    case S_RETURN:
        buf_puts(b, "return ");
        emit(b, s->e, indent, 1);
        break;
    case S_EXPECT:
        buf_puts(b, "expect ");
        emit(b, s->e, indent, 1);
        break;
    case S_EXPR: emit(b, s->e, indent, 1); break;
    case S_BREAK: buf_puts(b, "break"); break;
    case S_CONTINUE: buf_puts(b, "continue"); break;
    case S_IF:
        fmt_if(b, s, indent, comments);
        buf_putc(b, '\n');
        return;
    case S_WHILE:
    case S_FOR:
        if (s->kind == S_WHILE) buf_puts(b, "while ");
        else buf_printf(b, "for %s in ", s->name);
        emit(b, s->e, indent, 2);
        for (int i = 0; i < s->invariants.n; i++) {
            buf_putc(b, '\n');
            buf_indent(b, indent + 1);
            buf_puts(b, "invariant ");
            emit(b, s->invariants.v[i].e, indent + 1, 0);
        }
        fmt_measure(b, &s->measure, indent + 1);
        if (s->invariants.n || s->measure.n) {
            buf_putc(b, '\n');
            buf_indent(b, indent);
        } else {
            buf_putc(b, ' ');
        }
        fmt_block(b, &s->body, indent, comments);
        buf_putc(b, '\n');
        return;
    case S_PARALLEL:
        buf_puts(b, "parallel ");
        if (s->e) {
            emit(b, s->e, -1, 0);
            buf_putc(b, ' ');
        }
        fmt_block(b, &s->body, indent, comments);
        buf_putc(b, '\n');
        return;
    case S_MATCH:
        buf_puts(b, "match ");
        emit(b, s->e, indent, 2);
        buf_puts(b, " {\n");
        for (int i = 0; i < s->arms.n; i++) {
            Arm *a = s->arms.v[i];
            put_comments(b, &a->comments, indent + 1, comments);
            buf_indent(b, indent + 1);
            if (a->mod) buf_printf(b, "%s.", a->mod);
            if (a->type_name) buf_printf(b, "%s.", a->type_name);
            buf_puts(b, a->variant);
            for (int j = 0; j < a->nbinds; j++) buf_printf(b, "%s%s", j ? ", " : "(", a->binds[j]);
            buf_puts(b, a->nbinds ? ") => " : " => ");
            fmt_block(b, &a->body, indent + 1, comments);
            buf_putc(b, '\n');
        }
        buf_indent(b, indent);
        buf_puts(b, "}\n");
        return;
    }
    buf_puts(b, ";\n");
}

static void fmt_block(Buf *b, Block *blk, int indent, bool comments) {
    if (blk->n == 0 && (blk->tail.n == 0 || !comments)) {
        buf_puts(b, "{}");
        return;
    }
    buf_puts(b, "{\n");
    for (int i = 0; i < blk->n; i++) fmt_stmt(b, blk->v[i], indent + 1, comments);
    put_comments(b, &blk->tail, indent + 1, comments);
    buf_indent(b, indent);
    buf_putc(b, '}');
}

static void fmt_param_lines(Buf *b, Params *ps, int indent, bool comments) {
    for (int i = 0; i < ps->n; i++) {
        put_comments(b, &ps->v[i].comments, indent, comments);
        buf_indent(b, indent);
        buf_printf(b, "%s: ", ps->v[i].name);
        fmt_type(b, ps->v[i].te);
        buf_puts(b, ",\n");
    }
}

/* `(a: A, b: B)`, broken one per line when it would pass the width. */
static void fmt_params(Buf *b, Params *ps, int indent, int tail, bool comments) {
    bool broken = false;
    Buf flat = {0};
    for (int i = 0; i < ps->n; i++) {
        if (comments && ps->v[i].comments.n) broken = true;
        buf_printf(&flat, "%s%s: ", i ? ", " : "", ps->v[i].name);
        fmt_type(&flat, ps->v[i].te);
    }
    if (broken || column(b) + (int)flat.len + 2 + tail > WIDTH) {
        buf_puts(b, "(\n");
        fmt_param_lines(b, ps, indent + 1, comments);
        buf_indent(b, indent);
        buf_putc(b, ')');
    } else {
        buf_printf(b, "(%s)", buf_str(&flat));
    }
    buf_free(&flat);
}

static void fmt_head(Buf *b, Decl *d, bool comments) {
    if (d->kind == D_TEST) {
        buf_puts(b, "test ");
        fmt_text_literal(b, d->name, strlen(d->name));
        if (d->params.n) {
            buf_putc(b, ' ');
            fmt_params(b, &d->params, 0, 2, comments);
        }
    } else {
        Buf ret = {0};
        fmt_type(&ret, d->te);
        buf_printf(b, "%sfn %s", d->foreign ? "foreign " : "", d->name);
        fmt_tparams(b, d);
        if (d->params.n) fmt_params(b, &d->params, 0, (int)ret.len + 6, comments);
        else buf_puts(b, "()");
        buf_printf(b, " -> %s", buf_str(&ret));
        buf_free(&ret);
    }
    for (int i = 0; i < d->contracts.n; i++) {
        buf_puts(b, d->contracts.v[i].ensures ? "\n    ensures " : "\n    requires ");
        emit(b, d->contracts.v[i].e, 1, 0);
    }
    fmt_measure(b, &d->measure, 1);
}

void fmt_signature(Buf *b, Decl *d) {
    if (d->kind == D_FN || d->kind == D_TEST) fmt_head(b, d, false);
    else fmt_decl(b, d, false);
}

void fmt_decl(Buf *b, Decl *d, bool comments) {
    put_comments(b, &d->comments, 0, comments);
    switch (d->kind) {
    case D_FN:
    case D_TEST:
        fmt_head(b, d, comments);
        if (d->foreign) {
            buf_puts(b, ";\n");
            break;
        }
        buf_putc(b, d->contracts.n || d->measure.n ? '\n' : ' ');
        fmt_block(b, &d->body, 0, comments);
        buf_putc(b, '\n');
        break;
    case D_RECORD:
        buf_printf(b, "record %s", d->name);
        fmt_tparams(b, d);
        buf_puts(b, " {");
        if (d->params.n) buf_putc(b, '\n');
        fmt_param_lines(b, &d->params, 1, comments);
        buf_puts(b, "}\n");
        break;
    case D_ENUM:
        buf_printf(b, "enum %s", d->name);
        fmt_tparams(b, d);
        buf_puts(b, " {");
        if (d->variants.n) buf_putc(b, '\n');
        for (int i = 0; i < d->variants.n; i++) {
            Variant *v = &d->variants.v[i];
            put_comments(b, &v->comments, 1, comments);
            buf_indent(b, 1);
            buf_puts(b, v->name);
            if (v->fields.n) fmt_params(b, &v->fields, 1, 1, comments);
            buf_puts(b, ",\n");
        }
        buf_puts(b, "}\n");
        break;
    case D_REFINE:
        buf_printf(b, "type %s", d->name);
        fmt_tparams(b, d);
        buf_puts(b, " = ");
        fmt_type(b, d->te);
        buf_puts(b, " where ");
        emit(b, d->e, 0, 1);
        buf_puts(b, ";\n");
        break;
    case D_CONST:
        buf_printf(b, "const %s: ", d->name);
        fmt_type(b, d->te);
        buf_puts(b, " = ");
        emit(b, d->e, 0, 1);
        buf_puts(b, ";\n");
        break;
    }
}

void fmt_module(Buf *b, Module *m) {
    for (int i = 0; i < m->imports.n; i++) {
        Import *im = &m->imports.v[i];
        put_comments(b, &im->comments, 0, true);
        buf_printf(b, "import %s from ", im->alias);
        fmt_text_literal(b, im->path, strlen(im->path));
        if (im->hash) {
            buf_puts(b, " hash ");
            fmt_text_literal(b, im->hash, strlen(im->hash));
        }
        buf_puts(b, ";\n");
    }
    for (int i = 0; i < m->decls.n; i++) {
        if (i || m->imports.n) buf_putc(b, '\n');
        fmt_decl(b, m->decls.v[i], true);
    }
    if (m->tail.n && (m->decls.n || m->imports.n)) buf_putc(b, '\n');
    put_comments(b, &m->tail, 0, true);
    if (b->len == 0) buf_puts(b, "");
}
