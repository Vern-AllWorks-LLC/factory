/* Factory: programs as a service on standard input and output.
 *
 * Every message is one line of fields with a tab between them. JSON has no raw
 * tabs or line breaks, so shells can take the lines apart as easily as others.
 *
 *     to the caller                          from the caller
 *     ready    SCHEMA
 *     failed   DIAGNOSTICS    (and ends)
 *                                            call   FUNCTION  ARGUMENTS  OPTIONS
 *     foreign  FUNCTION  ARGUMENTS
 *                                            ok     RESULT
 *                                            error  MESSAGE      (a JSON string)
 *     result   RESULT  ANSWER
 *     fault    KIND  MESSAGE  ANSWER         (a fault, or a call that was refused)
 *
 * ARGUMENTS, OPTIONS and ANSWER are those of factory_call in factory.h.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include "bridge.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "factory.h"
#include "json.h"

#define MAX_LINE ((size_t)256 << 20)

static bool read_line(Buf *b) {
    int c;
    b->len = 0;
    while ((c = getchar()) != EOF && c != '\n') {
        if (b->len >= MAX_LINE) return false;
        buf_putc(b, (char)c);
    }
    if (b->len && b->p[b->len - 1] == '\r') b->len--;
    buf_str(b);
    return c != EOF || b->len > 0;
}

/* The next field; the line is cut where it ends. Missing fields are empty. */
static char *field(char **line) {
    char *f = *line, *tab = strchr(f, '\t');
    if (tab) *tab = 0;
    *line = tab ? tab + 1 : f + strlen(f);
    return f;
}

static void answer(void *ctx, const char *function, const char *arguments, factory_reply *reply) {
    (void)ctx;
    printf("foreign\t%s\t%s\n", function, arguments);
    fflush(stdout);
    Buf b = {0};
    if (!read_line(&b)) {
        factory_reply_error(reply, "the caller went away");
    } else {
        char *rest = b.p, *kind = field(&rest), *value = field(&rest);
        Buf message = {0};
        if (strcmp(kind, "ok") == 0) factory_reply_ok(reply, value);
        else if (strcmp(kind, "error") == 0 && json_text(value, strlen(value), &message)) factory_reply_error(reply, buf_str(&message));
        else factory_reply_error(reply, "the caller answered in a way that is not known here");
        buf_free(&message);
    }
    buf_free(&b);
}

/* Print an answer with its most useful parts in front. */
static void put_answer(const char *text) {
    size_t n = strlen(text), kn, mn;
    const char *k, *m, *bad;
    size_t bn;
    static const char good[] = "{\"ok\":true,\"result\":";
    if (strncmp(text, good, sizeof good - 1) == 0 && json_member(text, n, "result", &m, &mn)) {
        printf("result\t%.*s\t%s\n", (int)mn, m, text);
    } else if ((json_member(text, n, "fault", &bad, &bn) || json_member(text, n, "error", &bad, &bn)) &&
               json_member(bad, bn, "kind", &k, &kn) && json_member(bad, bn, "message", &m, &mn)) {
        printf("fault\t%.*s\t%.*s\t%s\n", (int)kn - 2, k + 1, (int)mn, m, text);
    }
    fflush(stdout);
}

int cmd_serve(const char *path) {
    factory_program *p = factory_load_file(path);
    if (!factory_ok(p)) {
        printf("failed\t%s\n", factory_diagnostics(p));
        factory_unload(p);
        return 1;
    }
    printf("ready\t%s\n", factory_schema(p));
    fflush(stdout);
    Buf b = {0};
    while (read_line(&b)) {
        if (!b.len) continue;
        char *rest = b.p, *kind = field(&rest);
        if (strcmp(kind, "call") != 0) {
            printf("fault\tbad_request\t\"a request starts with call\"\t{\"ok\":false,\"error\":{\"kind\":\"bad_request\",\"message\":\"a request starts with call\"}}\n");
            fflush(stdout);
            continue;
        }
        char *function = field(&rest), *arguments = field(&rest), *options = field(&rest);
        char *r = factory_call_with(p, function, *arguments ? arguments : NULL, *options ? options : NULL, answer, NULL);
        put_answer(r);
        factory_free(r);
    }
    buf_free(&b);
    factory_unload(p);
    return 0;
}

int cmd_call(const char *path, const char *function, const char *arguments, const char *options) {
    factory_program *p = factory_load_file(path);
    char *r = NULL;
    int status = 1;
    if (!factory_ok(p)) {
        printf("{\"ok\":false,\"diagnostics\":%s}\n", factory_diagnostics(p));
    } else {
        r = factory_call(p, function, arguments, options);
        puts(r);
        /* As with run: 3 for a fault, 2 for a call that was refused. */
        status = strncmp(r, "{\"ok\":true", 10) == 0 ? 0 : strncmp(r, "{\"ok\":false,\"error\"", 19) == 0 ? 2 : 3;
    }
    factory_free(r);
    factory_unload(p);
    return status;
}
