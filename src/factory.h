/* Factory: use Factory programs from C, and from any language that can call C.
 *
 *     factory_program *p = factory_load_file("prices.fact");
 *     if (!factory_ok(p)) puts(factory_diagnostics(p));
 *     char *answer = factory_call(p, "total", "{\"order\": {...}}", NULL);
 *     puts(answer);           // {"ok":true,"result":4998,...}
 *     factory_free(answer);
 *     factory_unload(p);
 *
 * All text is UTF-8, and all data is JSON in the form that json.encode uses.
 * A program may be called from several threads at once.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_H
#define FACTORY_H

#include <stddef.h>

#if defined(_WIN32) && defined(FACTORY_SHARED)
#ifdef FACTORY_BUILDING
#define FACTORY_API __declspec(dllexport)
#else
#define FACTORY_API __declspec(dllimport)
#endif
#elif defined(__GNUC__)
#define FACTORY_API __attribute__((visibility("default")))
#else
#define FACTORY_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct factory_program factory_program;

FACTORY_API const char *factory_version(void);

/* Load and check a program. The result is never NULL: if the file could not be
 * read or has errors, factory_ok is 0 and factory_diagnostics says why.
 *
 * With factory_load_text, `modules` is a JSON object from import paths to
 * source texts, or NULL. Nothing is read from disk. */
FACTORY_API factory_program *factory_load_file(const char *path);
FACTORY_API factory_program *factory_load_text(const char *name, const char *text, const char *modules);

/* No call may be running or follow. */
FACTORY_API void factory_unload(factory_program *program);

FACTORY_API int factory_ok(const factory_program *program);
/* The same list that `factory check --json` gives. Belongs to the program. */
FACTORY_API const char *factory_diagnostics(const factory_program *program);
/* JSON Schemas of the functions that can be called. Belongs to the program. */
FACTORY_API const char *factory_schema(const factory_program *program);

/* Call a function. `arguments` is a JSON object with a member for every
 * parameter that is not a capability; NULL stands for {}.
 *
 * `options` is a JSON object, or NULL. It is where authority is granted, and
 * without it a function gets nothing but Console:
 *
 *     allow_read, allow_write    a folder
 *     allow_env, allow_net, allow_run    lists of names
 *     allow_clock, allow_random  true
 *     max_steps, max_memory (MB), max_time (ms), seed    numbers
 *     input     text for console.read_line; without it there is none
 *     record    a new file for the journal of effects
 *     replay    a journal: effects are answered from it and nothing is touched
 *
 * The answer is a JSON object, to be released with factory_free:
 *
 *     {"ok":true,"result":...,"stdout":"","stderr":"","effects":0,"steps":12}
 *     {"ok":false,"fault":{...},"stdout":"",...}     the function faulted
 *     {"ok":false,"error":{"kind":"","message":""}}  it could not be called */
FACTORY_API char *factory_call(factory_program *program, const char *function, const char *arguments, const char *options);

FACTORY_API void factory_free(char *text);

/* ---- calling back ----
 * A program can declare functions that its host provides:
 *
 *     foreign fn price(host: Host, sku: Text) -> Result<Int, Text>;
 *
 * All of them go to one callback, with their name and a JSON object of the
 * arguments. It answers with factory_reply_ok and the result as JSON, or with
 * factory_reply_error and a message, which the program gets as Err. The answer
 * is checked against the declared type. The callback always runs on the thread
 * that is in factory_call, one at a time for each call. Setting a callback is
 * what grants Host. */
typedef struct factory_reply factory_reply;
typedef void (*factory_callback)(void *context, const char *function, const char *arguments, factory_reply *reply);
FACTORY_API void factory_set_host(factory_program *program, factory_callback callback, void *context);
/* Like factory_call, with a callback for this call only. */
FACTORY_API char *factory_call_with(factory_program *program, const char *function, const char *arguments, const char *options,
                                    factory_callback callback, void *context);
FACTORY_API void factory_reply_ok(factory_reply *reply, const char *json);
FACTORY_API void factory_reply_error(factory_reply *reply, const char *message);

#ifdef __cplusplus
}
#endif

#endif
