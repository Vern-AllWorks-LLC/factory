/* Factory: work on all files of a project at once.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_PROJECT_H
#define FACTORY_PROJECT_H

#include "ast.h"

typedef VEC(const char *) Files;

/* The .fact files below a folder, in order, as paths from where we are. Hidden
 * folders and those that other tools fill are left out. Returns an error
 * message, or NULL. */
const char *project_files(const char *folder, Files *out);
bool is_folder(const char *path);

/* A file with new text. */
typedef struct {
    const char *path, *text;
} Change;
typedef VEC(Change) Changes;

/* What the changes do to the project: they are refused if a file would have
 * errors that it does not have now, also one that only imports a changed file.
 * Then either all files are written, in canonical form, or none. Writes members
 * of a JSON object, starting with "ok". */
bool project_change(Changes *changes, bool write, Buf *out);

/* Call fn for each use of a declaration, given by its file and name, in files
 * that import that file and are not among the modules of p. */
void project_uses(Program *p, Decl *d, void (*fn)(void *ctx, Program *user, Decl *target), void *ctx);

int cmd_rename(const char *path, const char *from, const char *to, bool write, Buf *out);
/* Several edits, given as a JSON array: all of them, or none. */
int cmd_batch(const char *edits, size_t n, bool write, Buf *out);

#endif
