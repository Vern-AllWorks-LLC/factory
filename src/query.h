/* Factory: structural queries, hashes and edits.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_QUERY_H
#define FACTORY_QUERY_H

#include "ast.h"

/* A node id is its path in the syntax tree, such as `area.body.0.value.left`.
 * Editing one statement leaves the ids of its siblings' contents unchanged. */
typedef struct {
    const char *id, *kind;
    int start, end;
    Expr *e;
    Stmt *s;
    Decl *d;
} Node;

void visit_nodes(Module *m, void (*fn)(void *ctx, Node *n), void *ctx);
void visit_decl_nodes(Decl *d, void (*fn)(void *ctx, Node *n), void *ctx);
/* Id of the smallest node containing the span, or NULL. */
const char *node_at(Module *m, int start, int end);
bool find_node(Module *m, const char *id, Node *out);

/* Uses of declarations inside one declaration. */
void visit_refs(Decl *d, void (*fn)(void *ctx, Decl *target, int start, int end), void *ctx);

/* Set `group` and `recursive` on every declaration of a checked program. */
void find_groups(Program *p);

/* Hash of a declaration's canonical text, without comments. */
void decl_hash(Decl *d, char out[65]);
/* d and everything it depends on, in the order the text mentions them. The caller frees the array. */
int closure(Decl *d, Decl ***out);
/* Hash of a declaration together with everything it depends on. */
void closure_hash(Decl *d, char out[65]);
void program_hash(Program *p, char out[65]);
/* Declarations of the program that depend on d, directly or not. */
int dependents(Program *p, Decl *d, Decl ***out);

const char *decl_id(Decl *d);
Decl *find_symbol(Module *m, const char *id);

/* Command implementations. They write JSON and return an exit status. */
int cmd_ast(Program *p, Buf *out);
int cmd_hash(Program *p, Buf *out);
int cmd_schema(Program *p, const char *name, Buf *out);
int cmd_query(Program *p, int argc, char **argv, Buf *out);

typedef enum { EDIT_REPLACE, EDIT_DELETE, EDIT_BEFORE, EDIT_AFTER } EditKind;
int cmd_edit(const char *path, EditKind kind, const char *node, const char *text, const char *expect_hash,
             bool write, Buf *out);
const char *splice(Program *p, EditKind kind, const char *id, const char *text, const char *expect_hash, Buf *b, Decl **touched);

#endif
