/* Factory: JSON encoding, validation and schemas driven by types.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_JSON_H
#define FACTORY_JSON_H

#include "interp.h"

/* Why a type has no JSON form, or NULL if it has one. */
const char *json_unsupported(Type *t);
void json_encode(Interp *in, Buf *b, Value v, Type *t);
/* Strict: unknown, missing and repeated fields are errors, as are values that
 * break a refinement. On failure, writes a message with the JSON path. */
bool json_decode(Interp *in, const char *s, size_t n, Type *t, Value *out, Buf *error);

/* The raw text of one member of a JSON object, or false. */
bool json_member(const char *s, size_t n, const char *key, const char **val, size_t *vn);

/* Call fn for each member of an object or element of an array, whose key is NULL,
 * until it returns false. */
void json_each(const char *s, size_t n, bool (*fn)(void *ctx, const char *key, size_t kn, const char *val, size_t vn), void *ctx);
/* Member i of a JSON object: the raw key and value. */
bool json_entry(const char *s, size_t n, int i, const char **key, size_t *kn, const char **val, size_t *vn);
/* Element i of a JSON array. */
bool json_item(const char *s, size_t n, int i, const char **val, size_t *vn);
/* Decode a JSON string. */
bool json_text(const char *s, size_t n, Buf *out);
bool json_valid(const char *s, size_t n);

/* JSON Schema for the parameters of a function, or for one type. */
void json_schema_params(Buf *b, Params *ps);
void json_schema_type(Buf *b, Type *t);

#endif
