/* Factory: what differs between operating systems.
 * os_posix.c serves Linux, macOS, Android and iOS, and os_win.c Windows.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_OS_H
#define FACTORY_OS_H

#include <stdio.h>

#include "util.h"

/* Called first: binary streams and UTF-8 on systems that need telling. */
void os_setup(void);

int64_t os_now_ms(void); /* since 1970-01-01 UTC */
int64_t os_monotonic_ms(void);
void os_sleep_ms(int ms);
bool os_random(void *out, size_t n);

/* ---- a granted folder ----
 * Paths are relative, separated by `/`, and have no empty, `.` or `..` parts.
 * No path can lead outside the folder, because links on the way are refused.
 * Functions return NULL, or a message that says what went wrong. */
typedef struct Folder Folder;
Folder *os_open_folder(const char *path, const char **error);
void os_close_folder(Folder *f);
const char *os_read_beneath(Folder *f, const char *path, size_t max, Buf *out);
const char *os_write_beneath(Folder *f, const char *path, const char *data, size_t n, bool append);
const char *os_remove_beneath(Folder *f, const char *path);
typedef VEC(const char *) Names;
/* `path` may also be `.`, the folder itself. */
const char *os_list_beneath(Folder *f, const char *path, Names *out);

/* A file read piece by piece. */
typedef struct OsFile OsFile;
const char *os_open_beneath(Folder *f, const char *path, OsFile **out, int64_t *size);
int64_t os_read_file(OsFile *f, char *out, size_t n); /* 0 at the end, -1 on failure */
void os_close_file(OsFile *f);

/* ---- processes ---- */
typedef struct {
    char *const *argv; /* argv[0] is looked up in PATH unless it has a separator; there is no shell */
    char *const *env;  /* NAME=value, or NULL to pass on this process's own */
    const char *input;
    size_t input_len;
    int64_t timeout_ms;
    size_t max_output;
    bool (*cancelled)(void *ctx); /* or NULL */
    void *ctx;
} OsCommand;

typedef struct {
    int status; /* 128 + the signal number if a signal ended it */
    Buf out, err;
} OsResult;

/* Run to the end and collect the output. Returns NULL, or why it failed. */
const char *os_run(const OsCommand *c, OsResult *r);
/* Run with this process's own streams. Returns the status, or -1. */
int os_run_attached(char *const *argv);
/* Variables that programs need in order to run at all. */
extern const char *const os_basic_env[];
extern const int os_basic_env_count;
/* Path of this executable, or NULL. */
const char *os_self(void);

/* Wait for bytes on standard input. 0 at the end, -1 on failure. */
int os_read_input(char *out, int n);

/* ---- odds and ends ---- */
/* Create a file that only its owner can read; fails if it exists. */
FILE *os_create_private(const char *path);
/* Rename over an existing file. */
bool os_replace(const char *from, const char *to);
bool os_make_folder(const char *path); /* true if it is there afterwards */
char *os_temporary_folder(void);
void os_remove_file(const char *path);
void os_remove_folder(const char *path);
/* Whether an existing path, with links resolved, is inside the current folder. */
bool os_inside_current(const char *path);
/* Append in one piece, so that processes sharing a file do not mix lines. */
bool os_append_line(const char *path, const char *line, size_t n);
/* A shared library and its symbols; NULL if absent. */
void *os_load_library(const char *const *names, int n);
void *os_symbol(void *library, const char *name);

#endif
