/* Factory: maps.
 *
 * The entries of a map are in the order of their keys. Up to MAP_FLAT of them
 * are one array of keys and values, which is the fastest to search. A larger map
 * is a tree of two levels: blocks of at most MAP_BLOCK entries, and above them
 * the first key of each block. So a new key moves the entries of one block at
 * most, however large the map is.
 * Copyright (c) 2027 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_MAPS_H
#define FACTORY_MAPS_H

#include "interp.h"

#define MAP_FLAT 1024
#define MAP_BLOCK 256

/* Where an entry is, or would be: the block, and the place in it. */
typedef struct {
    int64_t block, i;
} MapPlace;

/* An entry is a pointer to its key. The value comes right after it. */
Value *map_entry(const Obj *m, MapPlace at);
/* The entry at this place, which then moves on, or NULL at the end. To go
 * through a map, start with {0, 0} and do not change the map. */
Value *map_next(const Obj *m, MapPlace *at);

/* The entry with a key, which stays with the caller; or NULL, and where it would be. */
Value *map_find(Interp *in, Obj *m, Value key, MapPlace *at);
/* Remove the entry that was found. The caller has released its key and value. */
void map_cut(Interp *in, Obj *m, MapPlace at);

/* For a tree: make `to`, an empty map, a copy; what it takes besides the
 * object; and let go of it. */
void tree_copy(Interp *in, Obj *to, const Obj *from);
size_t tree_size(const Obj *m);
void tree_free(Obj *m);

#endif
