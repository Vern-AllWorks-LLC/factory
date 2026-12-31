/* Factory: a Model Context Protocol server.
 *
 * JSON-RPC messages, one per line. Each tool call runs the matching command in
 * a child process, so nothing carries over between calls and a call that is
 * stuck can be ended.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include "mcp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "os.h"

#define CALL_SECONDS 120
#define MAX_REQUEST ((size_t)16 << 20)

/* `.` stands for all files, where that makes sense. */
#define FILE_PROP "\"file\":{\"type\":\"string\",\"description\":\"Path of a .fact file, relative to the served folder\"}"
#define TEXT_PROP(name, about) ",\"" name "\":{\"type\":\"string\",\"description\":\"" about "\"}"

static const struct {
    const char *name, *about, *props, *required;
} tools[] = {
    {"check", "Check types, effects, control flow and holes. Returns diagnostics with fixes.", FILE_PROP, "\"file\""},
    {"fix", "Apply the machine-applicable fixes to the file.", FILE_PROP, "\"file\""},
    {"format", "Rewrite the file in canonical form.", FILE_PROP, "\"file\""},
    {"test", "Run tests and search for inputs that break contracts.", FILE_PROP, "\"file\""},
    {"prove", "Try to prove that contracts hold for every input.", FILE_PROP TEXT_PROP("name", "Only this function"), "\"file\""},
    {"run", "Run main with the authority that the server was started with.",
     FILE_PROP ",\"arguments\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}}", "\"file\""},
    {"query", "Ask about the program: symbols, node ID, at LINE:COLUMN, refs NAME or impact NAME.",
     FILE_PROP TEXT_PROP("what", "symbols, node, at, refs or impact") TEXT_PROP("subject", "The id, position or name"),
     "\"file\",\"what\""},
    {"edit", "Replace, delete or insert next to one node. The file changes only if the result has no errors, or fewer than before, and files that import it do not break.",
     FILE_PROP TEXT_PROP("node", "Node id, from a diagnostic or a query") TEXT_PROP("action", "with, before, after or delete")
     TEXT_PROP("text", "The new code, except for delete") TEXT_PROP("expect_hash", "Refuse if the node no longer has this hash"),
     "\"file\",\"node\",\"action\""},
    {"edit_files", "Several edits at once, in one or more files: all of them, or none. Use it when a change affects other files.",
     "\"edits\":{\"type\":\"array\",\"description\":\"Applied in order\",\"items\":{\"type\":\"object\",\"properties\":{\"file\":{\"type\":\"string\"},"
     "\"source\":{\"type\":\"string\",\"description\":\"The whole text of a new or replaced file\"},"
     "\"node\":{\"type\":\"string\",\"description\":\"Otherwise, the node to edit, with one of with, before, after and delete\"},"
     "\"with\":{\"type\":\"string\"},\"before\":{\"type\":\"string\"},\"after\":{\"type\":\"string\"},\"delete\":{\"type\":\"boolean\"},"
     "\"expect_hash\":{\"type\":\"string\"}},\"required\":[\"file\"]}}", "\"edits\""},
    {"rename", "Rename a declaration and its uses in all files of the project.",
     FILE_PROP TEXT_PROP("old", "Current name") TEXT_PROP("new", "New name"), "\"file\",\"old\",\"new\""},
    {"schema", "JSON Schema of the functions and types in the file.", FILE_PROP, "\"file\""},
    {"builtins", "The standard library: every function with its signature.", "", ""},
};

typedef struct {
    const char *s;
    size_t n;
} Raw;

static bool member(Raw o, const char *key, Raw *out) { return json_member(o.s, o.n, key, &out->s, &out->n); }

/* A string member as C text, or NULL if it is absent, not a string, or has U+0000. */
static char *text_member(Raw o, const char *key) {
    Raw r;
    Buf b = {0};
    if (!member(o, key, &r) || !json_text(r.s, r.n, &b) || strlen(buf_str(&b)) != b.len) return buf_free(&b), NULL;
    char *s = arena_strn(b.p, b.len);
    buf_free(&b);
    return s;
}

static bool inside(const char *path) { return path[0] != '/' && path[0] != '-' && os_inside_current(path); }

typedef VEC(char *) Words;

static void word(Words *w, const char *s) { vec_push(*w, arena_strn(s, strlen(s))); }

/* The command line for a tool call. Returns what is wrong with the request, or NULL. */
static const char *build_call(const char *tool, Raw args, char **run_args, int nrun_args, Words *w, Raw *input) {
    word(w, os_self() ? os_self() : "factory");
    if (strcmp(tool, "builtins") == 0) return word(w, "builtins"), NULL;
    if (strcmp(tool, "edit_files") == 0) {
        if (!member(args, "edits", input)) return "`edits` is required";
        word(w, "edit");
        word(w, "--batch=-");
        word(w, "--write");
        return NULL;
    }
    char *file = text_member(args, "file");
    if (!file) return "`file` is required";
    static const char *const whole[] = {"check", "test", "prove", "fix", "format"};
    bool all = false;
    for (int i = 0; i < 5; i++) all |= strcmp(tool, whole[i]) == 0 && strcmp(file, ".") == 0;
    if (!all && !inside(file)) return "`file` must be an existing file inside the served folder";
    word(w, strcmp(tool, "format") == 0 ? "fmt" : tool);
    word(w, file);
    if (strcmp(tool, "fix") == 0 || strcmp(tool, "format") == 0) {
        word(w, "--write");
    } else if (strcmp(tool, "check") == 0 || strcmp(tool, "test") == 0) {
        word(w, "--json");
    } else if (strcmp(tool, "prove") == 0) {
        char *name = text_member(args, "name");
        word(w, "--json");
        if (name && *name == '-') return "`name` is not valid";
        if (name) word(w, name);
    } else if (strcmp(tool, "run") == 0) {
        Raw list;
        word(w, "--json");
        for (int i = 0; i < nrun_args; i++) word(w, run_args[i]);
        word(w, "--");
        if (member(args, "arguments", &list)) {
            Raw item;
            for (int i = 0; json_item(list.s, list.n, i, &item.s, &item.n); i++) {
                Buf b = {0};
                bool ok = json_text(item.s, item.n, &b) && strlen(buf_str(&b)) == b.len;
                if (ok) word(w, b.p);
                buf_free(&b);
                if (!ok) return "`arguments` must be a list of strings";
            }
        }
    } else if (strcmp(tool, "query") == 0) {
        char *what = text_member(args, "what"), *subject = text_member(args, "subject");
        if (!what || *what == '-') return "`what` is required";
        word(w, what);
        if (subject && *subject == '-') return "`subject` is not valid";
        if (subject && strcmp(what, "symbols") != 0) word(w, subject);
    } else if (strcmp(tool, "edit") == 0) {
        char *node = text_member(args, "node"), *action = text_member(args, "action"), *text = text_member(args, "text"),
             *hash = text_member(args, "expect_hash");
        if (!node || !action) return "`node` and `action` are required";
        bool del = strcmp(action, "delete") == 0;
        if (!del && strcmp(action, "with") != 0 && strcmp(action, "before") != 0 && strcmp(action, "after") != 0)
            return "`action` is with, before, after or delete";
        if (!del && !text) return "`text` is required";
        word(w, arena_printf("--node=%s", node));
        word(w, del ? "--delete" : arena_printf("--%s=%s", action, text));
        if (hash) word(w, arena_printf("--expect-hash=%s", hash));
        word(w, "--write");
    } else if (strcmp(tool, "rename") == 0) {
        char *from = text_member(args, "old"), *to = text_member(args, "new");
        if (!from || !to || *from == '-' || *to == '-') return "`old` and `new` are required";
        word(w, from);
        word(w, to);
        word(w, "--write");
    } else if (strcmp(tool, "schema") != 0) {
        return "there is no such tool";
    }
    return NULL;
}

static void put_content(Buf *b, const char *text, size_t n, bool error) {
    buf_puts(b, "{\"content\":[{\"type\":\"text\",\"text\":");
    if (utf8_count(text, n) < 0) text = "the output is not valid UTF-8", n = strlen(text), error = true;
    json_str(b, text, n);
    buf_printf(b, "}],\"isError\":%s}", error ? "true" : "false");
}

static void put_tools(Buf *b) {
    buf_puts(b, "{\"tools\":[");
    for (size_t i = 0; i < sizeof tools / sizeof *tools; i++) {
        buf_printf(b, "%s{\"name\":\"%s\",\"description\":", i ? "," : "", tools[i].name);
        json_cstr(b, tools[i].about);
        buf_printf(b, ",\"inputSchema\":{\"type\":\"object\",\"properties\":{%s},\"required\":[%s]}}", tools[i].props,
                   tools[i].required);
    }
    buf_puts(b, "]}");
}

static void put_error(Buf *b, int code, const char *msg) {
    buf_printf(b, "\"error\":{\"code\":%d,\"message\":", code);
    json_cstr(b, msg);
    buf_putc(b, '}');
}

/* Append the "result" or "error" member of the reply. */
static void answer(Buf *b, const char *method, Raw params, char **run_args, int nrun_args) {
    if (strcmp(method, "initialize") == 0) {
        char *version = text_member(params, "protocolVersion");
        buf_puts(b, "\"result\":{\"protocolVersion\":");
        json_cstr(b, version ? version : "2025-06-18");
        buf_puts(b, ",\"capabilities\":{\"tools\":{}},\"serverInfo\":{\"name\":\"factory\",\"version\":\"" FACTORY_VERSION "\"}}");
    } else if (strcmp(method, "ping") == 0) {
        buf_puts(b, "\"result\":{}");
    } else if (strcmp(method, "tools/list") == 0) {
        buf_puts(b, "\"result\":");
        put_tools(b);
    } else if (strcmp(method, "tools/call") == 0) {
        char *name = text_member(params, "name");
        Raw args = {"{}", 2};
        member(params, "arguments", &args);
        bool known = false;
        for (size_t i = 0; name && i < sizeof tools / sizeof *tools; i++) known |= strcmp(tools[i].name, name) == 0;
        if (!known) {
            put_error(b, -32602, "there is no such tool");
            return;
        }
        Words w = {0};
        Buf out = {0};
        Raw input = {"", 0};
        const char *bad = build_call(name, args, run_args, nrun_args, &w, &input);
        int status = 2;
        if (bad) {
            buf_puts(&out, bad);
        } else {
            vec_push(w, NULL);
            OsCommand c = {.argv = w.v, .input = input.s, .input_len = input.n, .timeout_ms = CALL_SECONDS * 1000, .max_output = MAX_REQUEST * 4};
            OsResult o = {0};
            const char *err = os_run(&c, &o);
            status = err ? -1 : o.status;
            buf_putn(&out, buf_str(&o.out), o.out.len);
            buf_putn(&out, buf_str(&o.err), o.err.len);
            if (err) buf_printf(&out, "the call did not finish: %s", err);
            else if (!out.len) buf_puts(&out, status == 0 ? "done" : "failed");
            buf_free(&o.out);
            buf_free(&o.err);
        }
        buf_puts(b, "\"result\":");
        /* Problems found in a program are an answer; only a failed call is an error. */
        put_content(b, buf_str(&out), out.len, bad || status < 0 || status == 2 || status > 128);
        buf_free(&out);
        free(w.v);
    } else {
        put_error(b, -32601, "there is no such method");
    }
}

int serve_mcp(char **run_args, int nrun_args) {
    Buf line = {0};
    for (bool open = true; open;) {
        int c;
        bool too_long = false;
        line.len = 0;
        while ((c = getchar()) != EOF && c != '\n') {
            if (line.len < MAX_REQUEST) buf_putc(&line, (char)c);
            else too_long = true;
        }
        open = c != EOF;
        if (!line.len) continue;
        /* What one message needs is gone when it has been answered. */
        Heap *heap = heap_new(NULL), *before = heap_use(heap);
        Raw msg = {buf_str(&line), line.len}, id = {"null", 4}, params = {"{}", 2};
        Buf out = {0};
        buf_puts(&out, "{\"jsonrpc\":\"2.0\",");
        if (too_long || utf8_count(msg.s, msg.n) < 0 || !json_valid(msg.s, msg.n)) {
            put_error(&out, -32700, "the message is not valid JSON");
        } else {
            char *method = text_member(msg, "method");
            bool has_id = member(msg, "id", &id);
            member(msg, "params", &params);
            if (!has_id && method) { /* a notification */
                buf_free(&out);
                heap_use(before);
                heap_free(heap);
                continue;
            }
            if (!method) put_error(&out, -32600, "the message has no method");
            else answer(&out, method, params, run_args, nrun_args);
        }
        buf_printf(&out, ",\"id\":%.*s}\n", (int)id.n, id.s);
        fwrite(out.p, 1, out.len, stdout);
        fflush(stdout);
        buf_free(&out);
        heap_use(before);
        heap_free(heap);
    }
    buf_free(&line);
    return 0;
}
