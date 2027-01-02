/* Factory: syntax tree, types, program and diagnostics.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_AST_H
#define FACTORY_AST_H

#include "util.h"

#define FACTORY_VERSION "0.6.2"

typedef struct Decl Decl;
typedef struct Module Module;
typedef struct Program Program;
typedef struct Type Type;
typedef struct Expr Expr;
typedef struct Stmt Stmt;

/* ---- types ---- */

typedef enum {
    TY_ERROR, TY_UNIT, TY_BOOL, TY_INT, TY_FLOAT, TY_TEXT, TY_BYTES,
    TY_LIST, TY_OPTION, TY_RESULT, TY_MAP, TY_NAMED, TY_CAP, TY_VAR
} TypeKind;

typedef enum {
    CAP_CONSOLE, CAP_FILE_READ, CAP_FILE_WRITE, CAP_ENV, CAP_CLOCK, CAP_RANDOM, CAP_PROCESS,
    CAP_NET, CAP_HOST,
    CAP_COUNT
} CapKind;

/* Types are interned: equal types are the same pointer. */
struct Type {
    TypeKind kind;
    Type *a, *b;      /* element, or key/value, or ok/err */
    Decl *decl;       /* TY_NAMED */
    int cap;          /* TY_CAP */
    const char *name; /* TY_VAR */
    Type *next;
};

/* A type as written in source. */
typedef struct TypeExpr {
    int start, end;
    const char *mod, *name;
    int name_start, name_end;
    struct TypeExpr *args[2];
    int nargs;
    Type *type; /* filled in by the checker */
} TypeExpr;

/* ---- expressions ---- */

typedef enum {
    E_INT, E_FLOAT, E_BOOL, E_TEXT, E_UNIT, E_LIST,
    E_NAME,      /* unresolved until checked */
    E_LOCAL, E_CONST,
    E_CALL,      /* user function once `decl` is set, builtin once `builtin` is set */
    E_CONSTRUCT, /* unresolved: record, variant, refinement, Some/None/Ok/Err */
    E_RECORD, E_VARIANT, E_REFINE, E_REFINE_FROM,
    E_FIELD, E_BINARY, E_UNARY, E_TRY, E_HOLE,
    E_PARALLEL, /* args[0] is a call, run once for each item of args[1]; `name` is the item;
                   args[2], if present, is the deadline */
    E_WITHIN    /* a deadline: args are a Clock and milliseconds */
} ExprKind;

typedef enum {
    OP_OR, OP_AND, OP_EQ, OP_NE, OP_LT, OP_LE, OP_GT, OP_GE,
    OP_ADD, OP_SUB, OP_CONCAT, OP_MUL, OP_DIV, OP_REM, OP_NEG, OP_NOT
} Op;

struct Builtin;

struct Expr {
    ExprKind kind;
    int start, end;
    Type *type;
    const char *mod, *name, *variant;
    int name_start, name_end; /* span of `name`, used by rename */
    int64_t ival;
    double fval;
    const char *text;
    int text_len;
    Op op;
    Expr **args;
    const char **labels; /* field labels in constructions; entries may be NULL */
    int *order;          /* argument index -> field index */
    int nargs;
    bool has_parens; /* source was parenthesised, or a construction had an argument list */
    bool move;       /* last use of this local before it is overwritten */
    bool first_last; /* a call that evaluates its first argument, a local, after the others */
    int index;       /* slot, field index or variant tag */
    int number;      /* position in the tables of a compiled program */
    Module *home;    /* where it is, in a compiled program */
    Decl *decl;
    const struct Builtin *builtin;
};

/* ---- statements ---- */

typedef VEC(const char *) Comments;

typedef struct {
    Stmt **v;
    int n, cap;
    int start, end;
    bool must_leave; /* a branch without a value, where one is wanted */
    Comments tail;
} Block;

typedef struct {
    Comments comments;
    int start, end;
    const char *mod, *type_name, *variant;
    int name_start, name_end;
    Expr *is;    /* a text or number, in a `match` on one */
    bool other;  /* `_`, for all other texts or numbers */
    const char **binds;
    int *bind_at; /* where each name starts */
    int *slots; /* -1 for `_` */
    int nbinds;
    int tag;
    Decl *decl;
    Block body;
} Arm;

typedef struct {
    bool ensures;
    int start, end;
    Expr *e;
} Contract;

typedef VEC(Contract) Contracts;

/* What gets smaller with every round of a loop or recursive call: up to this
 * many integers, compared from the first. */
#define MAX_MEASURE 3
typedef VEC(Expr *) Measure;

typedef enum {
    S_LET, S_VAR, S_SET, S_IF, S_WHILE, S_FOR, S_MATCH, S_RETURN, S_EXPECT, S_EXPR,
    S_BREAK, S_CONTINUE,
    S_PARALLEL /* the body holds `let` statements only; `e` is the deadline, if any */
} StmtKind;

struct Stmt {
    StmtKind kind;
    int start, end;
    Comments comments;
    const char *name;
    int name_start, name_end;
    TypeExpr *te;
    Expr *e;
    Block body, els;
    bool has_else;
    int number;
    /* `return match x { A => 1, B => 2 };` is kept as the statement that it
     * stands for, `match x { A => { return 1; } B => { return 2; } }`, where this
     * marks the `match` or `if` and the statements that were not written. With
     * `let` and `var`, that statement is the body of the declaration, which has
     * no expression of its own. */
    bool as_value;
    VEC(Arm *) arms;
    Contracts invariants; /* of a loop */
    Measure measure;      /* of a while loop */
    int slot;
};

/* ---- declarations ---- */

typedef struct {
    Comments comments;
    const char *name;
    int start, end;
    TypeExpr *te;
} Param;

typedef VEC(Param) Params;

typedef struct {
    Comments comments;
    const char *name;
    int start, end;
    Params fields;
} Variant;

typedef enum { D_RECORD, D_ENUM, D_REFINE, D_CONST, D_FN, D_TEST } DeclKind;

struct Decl {
    DeclKind kind;
    Module *mod;
    Comments comments;
    const char *name;
    int name_start, name_end;
    int start, end;
    Params params; /* function or test parameters, or record fields */
    VEC(Variant) variants;
    TypeExpr *te; /* const type, refinement base, or function result */
    Expr *e;      /* const value or refinement predicate */
    Contracts contracts;
    Measure measure;
    int group;       /* functions that can call each other share a group */
    bool recursive;  /* can reach itself */
    bool tangled;    /* and does so through the condition of a type */
    Block body;
    int nslots;
    Type *type;
    /* Generics. A generic declaration is checked once with its parameters
     * opaque. Each use with concrete types is a separate copy, an instance. */
    VEC(const char *) tparams;
    Type **targs;     /* one per parameter: opaque in the original, given in an instance */
    Decl *generic;    /* the original, in an instance */
    Decl *pristine;   /* an unchecked copy to instantiate from */
    Decl *sample;     /* the instance that tests use */
    bool foreign;     /* provided by the host program; it has no body */
    bool opaque;      /* an instance whose arguments mention someone's type parameters */
    int min_depth; /* least nesting of a value of this type; 0 = not constructible */
    int mark;
    int stamp, stamp_index; /* membership in the set being collected */
    int number;             /* position in the tables of a compiled program */
    void (*native)(void);   /* the compiled function, a NativeFn */
    int proof;              /* index of its result while proving */
};

typedef struct {
    Comments comments;
    const char *alias, *path, *hash;
    int start, end, hash_start, hash_end;
    Module *mod;
    bool used;
} Import;

struct Module {
    Program *prog;
    const char *path; /* as displayed */
    const char *src;
    int len;
    VEC(Import) imports;
    VEC(Decl *) decls;
    Comments tail;
    bool parsed_ok; /* no syntax errors at all */
    bool broken;    /* some declaration was skipped, so checking would only cascade */
    int state; /* 1 = loading, 2 = loaded */
    Decl **index; /* declarations by name */
    int index_size;
};

/* ---- diagnostics ---- */

typedef enum { SEV_ERROR, SEV_WARNING, SEV_HOLE } Severity;

/* MACHINE: preserves the meaning the author evidently intended; `factory fix`
 * applies it. SUGGESTION: a candidate that needs judgement. */
typedef enum { FIX_MACHINE, FIX_SUGGESTION } FixKind;

typedef struct {
    const char *title;
    FixKind kind;
    int start, end;
    const char *text;
} Fix;

typedef struct {
    const char *name;
    Type *type;
} ScopeEntry;

typedef struct {
    Severity sev;
    const char *code;
    Module *mod;
    int start, end;
    const char *message;
    const char *expected, *actual;
    VEC(Fix) fixes;
    VEC(ScopeEntry) scope;
    int cwe; /* above zero for a finding of the security scan: its CWE number */
} Diag;

struct Program {
    VEC(Module *) mods;  /* mods.v[0] is the prelude, mods.v[1] the root file */
    VEC(Module *) order; /* every module after the modules it imports */
    Module *prelude, *root;
    const char *root_dir;
    VEC(Diag *) diags;
    VEC(Expr *) static_calls; /* literal calls whose contracts are checked early */
    VEC(Module *) static_mods;
    VEC(Decl *) instances;
    int pending;     /* instances before this one are checked */
    int mute;        /* above zero, diagnostics are only counted */
    int muted_errors;
    int errors, warnings, holes;
    int security; /* warnings of the security scan */
};

Diag *diag(Module *m, Severity sev, const char *code, int start, int end, const char *fmt, ...)
    PRINTF_LIKE(6, 7);
/* What to use instead of a method that other languages have. */
const char *method_hint(const char *name);
void diag_fix(Diag *d, FixKind kind, int start, int end, const char *text, const char *title);
void line_col(const char *src, int len, int off, int *line, int *col);
void diags_json(Program *p, Buf *out);
void diags_text(Program *p, Buf *out);
/* Only the findings of the security scan. */
void security_json(Program *p, Buf *out);
void security_text(Program *p, Buf *out);
/* Explanation for a diagnostic code, or NULL. */
const char *diag_explain(const char *code);
void diag_codes(Buf *out);

/* ---- phases ---- */

/* Parse one module's source, appending its declarations. */
void parse_module(Module *m);
/* Parse a standalone fragment; returns NULL if it is not exactly one expression. */
Expr *parse_expr_fragment(const char *src);
/* Files that are not read from disk: those of a compiled program, or those an
 * editor has open. Paths are compared as load_program and imports form them. */
typedef struct {
    const char *path, *text;
    size_t len;
} SourceFile;
extern _Thread_local const SourceFile *memory_files;
extern _Thread_local int memory_file_count;
extern _Thread_local bool memory_files_only; /* never read from disk */

/* Load the root file and its imports. If `override` is set, it replaces the root text. */
Program *load_program(const char *path, const char *override);
void check_program(Program *p);

/* A copy of a declaration that has not been checked. */
Decl *clone_decl(Decl *d);
/* The declaration as written, for an instance of a generic. */
Decl *decl_origin(Decl *d);

/* Canonical source text. */
void fmt_module(Buf *b, Module *m);
void fmt_decl(Buf *b, Decl *d, bool comments);
void fmt_expr(Buf *b, Expr *e);
void fmt_type(Buf *b, TypeExpr *t);
void fmt_text_literal(Buf *b, const char *s, size_t n);
void fmt_signature(Buf *b, Decl *d);

/* Type helpers. */
Type *type_make(TypeKind k, Type *a, Type *b, Decl *d, int cap, const char *name);
const char *type_name(Type *t);
extern const char *const cap_names[CAP_COUNT];
int decl_find_field(Params *ps, const char *name);
/* Least nesting depth of values for these fields. */
int fields_depth(Params *ps);

#endif
