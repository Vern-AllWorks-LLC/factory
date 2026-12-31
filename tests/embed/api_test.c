/* Factory: tests of the interface for host programs. Usage: api_test FOLDER
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include <pthread.h>
#include <stdio.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/factory.h"

static int checks, failures;

static void check(const char *what, const char *got, const char *want) {
    checks++;
    if (got && strstr(got, want)) return;
    failures++;
    printf("FAIL api %s: no '%s' in\n     %s\n", what, want, got ? got : "(null)");
}

static void call(factory_program *p, const char *what, const char *fn, const char *args, const char *options, const char *want) {
    char *r = factory_call(p, fn, args, options);
    check(what, r, want);
    factory_free(r);
}

typedef struct {
    factory_program *p;
    pthread_t thread;
    int calls, wrong_thread;
} Shop;

static void price(void *ctx, const char *function, const char *arguments, factory_reply *reply) {
    Shop *s = ctx;
    s->calls++;
    s->wrong_thread += !pthread_equal(pthread_self(), s->thread);
    if (strcmp(function, "price") != 0) factory_reply_error(reply, "what?");
    else if (strstr(arguments, "bolt")) factory_reply_ok(reply, "25");
    else if (strstr(arguments, "text")) factory_reply_ok(reply, "\"many\"");
    else if (strstr(arguments, "junk")) factory_reply_ok(reply, "{\xff");
    else if (strstr(arguments, "silent")) return;
    else if (strstr(arguments, "again")) {
        /* A callback may call Factory. */
        char *r = factory_call(s->p, "divide", "{\"a\": 84, \"b\": 2}", NULL);
        factory_reply_ok(reply, strstr(r, "\"result\":42") ? "42" : "0");
        factory_free(r);
    } else factory_reply_error(reply, "no such item");
}

static void *hammer(void *arg) {
    factory_program *p = arg;
    for (int i = 0; i < 40; i++) {
        char args[64], want[64];
        snprintf(args, sizeof args, "{\"a\": %d, \"b\": 3}", i * 3);
        snprintf(want, sizeof want, "\"result\":%d,", i);
        char *r = factory_call(p, "divide", args, NULL);
        if (!strstr(r, want)) return factory_free(r), (void *)"a call gave a wrong answer";
        factory_free(r);
    }
    return NULL;
}

static void *load_many(void *arg) {
    (void)arg;
    for (int i = 0; i < 20; i++) {
        char text[200];
        snprintf(text, sizeof text, "record R%d { x: Int }\nfn f(r: R%d) -> Int { return r.x + %d; }", i, i, i);
        factory_program *p = factory_load_text("t.fact", text, NULL);
        char *r = factory_ok(p) ? factory_call(p, "f", "{\"r\":{\"x\":1}}", NULL) : NULL;
        char want[64];
        snprintf(want, sizeof want, "\"result\":%d,", i + 1);
        bool ok = r && strstr(r, want);
        factory_free(r);
        factory_unload(p);
        if (!ok) return (void *)"a loaded program gave a wrong answer";
    }
    return NULL;
}

int main(int argc, char **argv) {
    char path[1000], options[1200];
    const char *folder = argc > 1 ? argv[1] : "tests/embed";
    snprintf(path, sizeof path, "%s/shop.fact", folder);

    factory_program *p = factory_load_file(path);
    if (!factory_ok(p)) return printf("FAIL api load: %s\n", factory_diagnostics(p)), 1;
    check("schema", factory_schema(p), "\"name\":\"divide\"");
    check("schema leaves out capabilities", factory_schema(p), "\"required\":[\"path\"]");
    call(p, "result", "divide", "{\"a\": 7, \"b\": 2}", NULL, "{\"ok\":true,\"result\":3,");
    call(p, "contract", "divide", "{\"a\": 7, \"b\": 0}", NULL, "\"kind\":\"requires_failed\"");
    call(p, "wrong type", "divide", "{\"a\": 7, \"b\": \"x\"}", NULL, "argument `b`: $: expected a number");
    call(p, "missing", "divide", "{\"a\": 7}", NULL, "argument `b` is missing");
    call(p, "unknown argument", "divide", "{\"a\": 7, \"b\": 1, \"c\": 2}", NULL, "has no parameter `c`");
    call(p, "not an object", "divide", "[1]", NULL, "\"bad_arguments\"");
    call(p, "not JSON", "divide", "{\"a\": 7", NULL, "\"bad_arguments\"");
    call(p, "no function", "nothing", NULL, NULL, "\"no_function\"");
    call(p, "foreign is not callable", "price", "{\"sku\":\"x\"}", NULL, "\"no_function\"");
    call(p, "console and options", "greet", "{\"name\": \"\xc3\xa9va\"}", NULL, "\"result\":\"HELLO \xc3\xa9VA!\",\"stdout\":\"greeting \xc3\xa9va\\n\"");
    call(p, "option given", "greet", "{\"name\": \"x\", \"title\": \"dr \"}", NULL, "HELLO DR X!");
    call(p, "not granted", "read", "{\"path\": \"money.fact\"}", NULL, "\"not_granted\"");
    snprintf(options, sizeof options, "{\"allow_read\": \"%s\"}", folder);
    call(p, "granted", "read", "{\"path\": \"money.fact\"}", options, "fn shout");
    call(p, "outside", "read", "{\"path\": \"../run.sh\"}", options, "permission_denied");
    call(p, "bad option", "divide", "{\"a\": 7, \"b\": 2}", "{\"allow_everything\": true}", "no option `allow_everything`");
    call(p, "deep recursion", "deep", "{\"n\": 9000}", NULL, "\"result\":9000");
    call(p, "endless recursion", "deep", "{\"n\": -1}", NULL, "\"call_depth\"");
    call(p, "steps", "spin", "{\"n\": 1}", "{\"max_steps\": 5000}", "\"step_limit\"");
    call(p, "time", "spin", "{\"n\": 1}", "{\"max_time\": 60}", "\"time_limit\"");
    call(p, "no input", "lines", NULL, NULL, "[null,null,null]");
    call(p, "input", "lines", NULL, "{\"input\": \"a\\r\\nb\"}", "[\"a\",\"b\",null]");

    call(p, "no host", "total", "{\"lines\": []}", NULL, "\"not_granted\"");
    Shop shop = {.p = p, .thread = pthread_self()};
    factory_set_host(p, price, &shop);
    call(p, "callback", "total", "{\"lines\": [{\"sku\": \"bolt\", \"count\": 4}]}", NULL, "\"result\":{\"Ok\":100}");
    call(p, "callback error", "total", "{\"lines\": [{\"sku\": \"gold\", \"count\": 4}]}", NULL, "{\"Err\":\"no such item\"}");
    call(p, "callback contract", "total", "{\"lines\": [{\"sku\": \"\", \"count\": 4}]}", NULL, "requires_failed");
    call(p, "callback of the wrong type", "total", "{\"lines\": [{\"sku\": \"text\", \"count\": 4}]}", NULL, "wrong form");
    call(p, "callback with junk", "total", "{\"lines\": [{\"sku\": \"junk\", \"count\": 4}]}", NULL, "wrong form");
    call(p, "callback without an answer", "total", "{\"lines\": [{\"sku\": \"silent\", \"count\": 4}]}", NULL, "no answer");
    call(p, "callback that calls", "total", "{\"lines\": [{\"sku\": \"again\", \"count\": 1}]}", NULL, "{\"Ok\":42}");
    shop.calls = 0;
    call(p, "callbacks from tasks", "total_at_once",
         "{\"lines\": [{\"sku\": \"bolt\", \"count\": 1}, {\"sku\": \"gold\", \"count\": 1}, {\"sku\": \"bolt\", \"count\": 1}]}", NULL,
         "[{\"Ok\":25},{\"Err\":\"no such item\"},{\"Ok\":25}]");
    if (shop.calls != 3 || shop.wrong_thread) failures++, printf("FAIL api callbacks: %d calls, %d on another thread\n", shop.calls, shop.wrong_thread);

    remove("api.jsonl");
    call(p, "record", "total", "{\"lines\": [{\"sku\": \"bolt\", \"count\": 4}]}", "{\"record\": \"api.jsonl\"}", "{\"Ok\":100}");
    factory_set_host(p, NULL, NULL);
    call(p, "replay without a host", "total", "{\"lines\": [{\"sku\": \"bolt\", \"count\": 4}]}", "{\"replay\": \"api.jsonl\"}", "{\"Ok\":100}");
    call(p, "replay of another call", "total", "{\"lines\": []}", "{\"replay\": \"api.jsonl\"}", "\"bad_journal\"");
    remove("api.jsonl");

    pthread_t t[6];
    for (int i = 0; i < 6; i++) pthread_create(&t[i], NULL, i % 2 ? hammer : load_many, p);
    for (int i = 0; i < 6; i++) {
        void *problem;
        pthread_join(t[i], &problem);
        checks++;
        if (problem) failures++, printf("FAIL api threads: %s\n", (char *)problem);
    }
    factory_unload(p);

    p = factory_load_text("main.fact", "import a from \"lib/a.fact\";\nfn f() -> Int { return a.one(); }",
                          "{\"lib/a.fact\": \"fn one() -> Int { return 1; }\"}");
    check("modules", factory_diagnostics(p), "NOT_CANONICAL");
    call(p, "modules", "f", NULL, NULL, "\"result\":1");
    factory_unload(p);
    snprintf(options, sizeof options, "import a from \"money.fact\";\nfn f() -> Text { return a.shout(\"x\"); }");
    p = factory_load_text(path, options, NULL);
    check("text reads no files", factory_diagnostics(p), "IMPORT_FAILED");
    call(p, "a program with errors", "f", NULL, NULL, "\"bad_program\"");
    factory_unload(p);
    p = factory_load_file("nowhere.fact");
    check("no file", factory_diagnostics(p), "cannot read");
    factory_unload(p);
    printf("api: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
