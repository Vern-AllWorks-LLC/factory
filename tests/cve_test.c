/* Factory: tests of the advanced security scan, without the network.
 * Usage: cve_test FOLDER, an empty folder that it may write to.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#include "../src/os.h"
#include "../src/net.h"
#ifndef _WIN32
#include <sys/stat.h>
#endif

static const char *fake_send(HttpCall *c, HttpReply *r);
static const char *fake_library(void);
static const char *fake_run(const OsCommand *c, OsResult *r);
static void fake_sleep(int64_t ms);
#define http_send fake_send
#define http_library fake_library
#define os_run fake_run
#define os_sleep_ms fake_sleep
#include "../src/cve.c"

static int checks, failed, asked, slept, started;
static const char *mode = "good", *last_keyword = "";

static void ok(bool good, const char *what) {
    checks++;
    if (!good) failed++, printf("FAIL %s\n", what);
}

#define RECORD(id, product, versions, more) \
    "{\"cve\":{\"cveMetadata\":{\"cveId\":\"" id "\"},\"containers\":{\"cna\":{\"title\":\"About " id "\",\"affected\":[{\"product\":\"" product "\",\"versions\":[" versions "]" more "}]}}}}"
#define RANGE(from, key, to) "{\"version\":\"" from "\",\"status\":\"affected\",\"" key "\":\"" to "\"}"

static const char records[] =
    RECORD("CVE-2000-0001", "curl", RANGE("7.0", "lessThan", "8.1.0"), "") ","                      /* applies, repaired in 8.1.0 */
    RECORD("CVE-2000-0002", "curl", RANGE("7.0", "lessThan", "8.0.0"), "") ","                      /* repaired before */
    RECORD("CVE-2000-0003", "curl", RANGE("8.0.0", "lessThanOrEqual", "8.0.0"), "") ","             /* applies */
    RECORD("CVE-2000-0004", "curl", RANGE("8.4.0", "lessThan", "8.4.0"), "") ","                    /* means: before 8.4.0 */
    RECORD("CVE-2000-0005", "other", RANGE("0", "lessThan", "9"), "") ","                           /* other software */
    RECORD("CVE-2000-0006", "curl", "{\"version\":\"8.0.0\",\"status\":\"unaffected\"}", ",\"defaultStatus\":\"affected\"") ","
    RECORD("CVE-2000-0007", "curl", "{\"version\":\"7.9\",\"status\":\"unaffected\"}", ",\"defaultStatus\":\"affected\"") "," /* applies */
    RECORD("CVE-2000-0008", "curl", "{\"version\":\"0a1b2c3d4e\",\"status\":\"affected\",\"lessThan\":\"99aabbccdd\",\"versionType\":\"git\"}", "") ","
    RECORD("CVE-2000-0009", "curl", "{\"version\":\"all of them\",\"status\":\"affected\"}", "") ","
    RECORD("CVE-2000-0001", "curl", RANGE("7.0", "lessThan", "8.1.0"), "") ",7,{},{\"cve\":[]}";

static const char *fake_send(HttpCall *c, HttpReply *r) {
    const char *k;
    size_t n;
    asked++;
    ok(strcmp(c->url, "https://search.cve.org/search") == 0 && strcmp(c->method, "POST") == 0, "the address");
    ok(json_valid(c->body, c->body_len), "the question is JSON");
    ok(!strstr(c->body, "hidden"), "nothing from the program is sent");
    last_keyword = json_member(c->body, c->body_len, "keywordSearch", &k, &n) ? arena_strn(k, n) : "";
    if (strcmp(mode, "offline") == 0) return "could not connect";
    r->status = strcmp(mode, "busy") == 0 || (strcmp(mode, "busy once") == 0 && asked == 1) ? 429 : strcmp(mode, "broken") == 0 ? 500 : 200;
    if (strcmp(mode, "nonsense") == 0) buf_puts(&r->body, "{\"hello\":1}");
    else if (strcmp(mode, "html") == 0) buf_puts(&r->body, "<html>");
    else if (strcmp(mode, "after") == 0)
        buf_printf(&r->body, "{\"records\":[%s],\"pagination\":{\"totalResults\":2}}",
                   RECORD("CVE-2000-0011", "curl", RANGE("8.0", "lessThanOrEqual", "8.6.0"), "") "," RECORD("CVE-2000-0012", "curl", RANGE("8.0", "lessThan", "8.5.0"), "") ","
                   RECORD("CVE-2000-0013", "curl", RANGE("8.4.0", "lessThanOrEqual", "8.4.0") "," RANGE("8.10.1", "lessThanOrEqual", "8.10.1") "," RANGE("8.9.0", "lessThanOrEqual", "8.9.0"), ""));
    else buf_printf(&r->body, "{\"records\":[%s],\"pagination\":{\"totalResults\":%d}}", records, strcmp(mode, "pages") == 0 ? 1200 : 9);
    return NULL;
}
static const char *library = "libcurl/8.0.0 Strange/1.0 zlib/1.3.1.suffix";
static const char *fake_library(void) { return library; }
static const char *fake_run(const OsCommand *c, OsResult *r) {
    started++;
    ok(strcmp(c->argv[0], "git") == 0 && strcmp(c->argv[1], "--version") == 0, "only known programs are started");
    buf_puts(&r->out, "git version 8.0.0.windows.1\n");
    return NULL;
}
static void fake_sleep(int64_t ms) { slept += (int)ms; }

static Program *scan(const char *folder, const char *m, const char *source, Buf *json) {
    static int n;
    mode = m, asked = slept = started = 0;
    const char *cache = arena_printf("%s/cache%d", folder, ++n), *path = arena_printf("%s/p.fact", folder);
#ifdef _WIN32
    _putenv_s("LOCALAPPDATA", cache);
#else
    setenv("XDG_CACHE_HOME", cache, 1);
#endif
    write_file_atomic(path, source, strlen(source));
    Program *p = load_program(path, NULL);
    check_program(p);
    ok(!p->errors, "the program checks");
    json->len = 0;
    check_cves(p, false, json);
    ok(json_valid(buf_str(json), json->len), "the report is JSON");
    return p;
}

static Diag *find(Program *p, const char *code) {
    for (int i = 0; i < p->diags.n; i++)
        if (strcmp(p->diags.v[i]->code, code) == 0) return p->diags.v[i];
    return NULL;
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
#ifndef _WIN32
    umask(0); /* as careless as a system can be */
#endif
    static const struct {
        const char *a, *b;
        int order;
    } versions[] = {{"1.2", "1.10", -1}, {"1.1.1", "1.1.1a", -1}, {"1.1.1w", "1.1.1a", 1}, {"3.0.0-beta1", "3.0.0", -1}, {"3.0-rc2", "3.0-rc10", -1},
                    {"v2.0", "2.0.0", 0}, {"1.2.3", "1.2.3", 0}, {"9.6p1", "9.6", 1}, {"", "0", 0}, {"99999999999999999999999", "1", 1}};
    for (size_t i = 0; i < sizeof versions / sizeof *versions; i++) {
        ok(compare_versions(versions[i].a, versions[i].b) == versions[i].order, versions[i].a);
        ok(compare_versions(versions[i].b, versions[i].a) == -versions[i].order, versions[i].b);
    }
    ok(strcmp(version_in("OpenSSL 1.1.1w  11 Sep 2023"), "1.1.1w") == 0, "version of openssl");
    ok(strcmp(version_in("OpenSSH_9.6p1, OpenSSL"), "9.6p1") == 0, "version of ssh");
    ok(strcmp(version_in("v22.23.5\n"), "22.23.5") == 0 && strcmp(version_in("1.3.1.suffix"), "1.3.1") == 0, "version of node and zlib");
    ok(!version_in("") && !version_in("no number 7"), "no version");

    static const char net[] = "fn main(net: Net) -> Int {\n    let hidden: HttpRequest = HttpRequest(method: \"GET\", url: \"https://hidden.example/\", headers: map.empty(), body: bytes.from_text(\"\"), timeout_ms: 1);\n"
                              "    let r: Result<HttpResponse, Text> = net.request(net, hidden);\n    return text.length(json.encode(r));\n}\n";
    static const char run[] = "fn main(process: Process) -> Int {\n    let a: Result<ProcessOutput, Text> = process.run(process, [\"git\", \"log\"], \"\", 1);\n"
                              "    let b: Result<ProcessOutput, Text> = process.run(process, [\"./hidden\", \"x\"], \"\", 1);\n    return text.length(json.encode([a, b]));\n}\n";
    static const char flawed[] = "fn page(hidden: Text) -> Text {\n    return \"<b>\" ++ hidden ++ \"</b>\";\n}\n";
    static const char plain[] = "fn f() -> Int {\n    return 1;\n}\n";
    Buf j = {0};

    Program *p = scan(argv[1], "good", net, &j);
    Diag *d = find(p, "KNOWN_VULNERABILITY");
    ok(d && strstr(d->message, "libcurl 8.0.0") && strstr(d->message, "in 4 CVE records") && strstr(d->message, "Update it to 8.4.0"), "the records that apply");
    ok(strstr(buf_str(&j), "CVE-2000-0001") && strstr(buf_str(&j), "CVE-2000-0003") && strstr(buf_str(&j), "CVE-2000-0004") && strstr(buf_str(&j), "CVE-2000-0007"), "they are listed");
    ok(!strstr(buf_str(&j), "CVE-2000-0002") && !strstr(buf_str(&j), "0005") && !strstr(buf_str(&j), "0006") && !strstr(buf_str(&j), "0008") && !strstr(buf_str(&j), "0009"), "the others are not");
    ok(asked == 3 && strstr(buf_str(&j), "\"complete\":true") && !find(p, "SCAN_INCOMPLETE"), "it is complete");
#ifndef _WIN32
    struct stat st;
    ok(stat(cache_path("3|libcurl|8.0.0"), &st) == 0 && (st.st_mode & 0777) == 0600, "what is kept is private");
#endif
    /* The same again, from what was kept. */
    asked = 0, mode = "offline", j.len = 0;
    p = load_program(arena_printf("%s/p.fact", argv[1]), NULL);
    check_program(p);
    check_cves(p, false, &j);
    ok(asked == 0 && find(p, "KNOWN_VULNERABILITY") && strstr(buf_str(&j), "CVE-2000-0004"), "answers are kept for a day");

    /* The last bad version, given as a range and as a list of single versions. */
    library = "libcurl/8.4.0";
    p = scan(argv[1], "after", net, &j);
    d = find(p, "KNOWN_VULNERABILITY");
    ok(d && strstr(d->message, "in 3 CVE records") && strstr(d->message, "Update it to a version after 8.10.1") && strstr(buf_str(&j), "\"last_affected\":\"8.6.0\""), "the last affected version");
    library = "libcurl/8.0.0 Strange/1.0 zlib/1.3.1.suffix";

    static const char *const bad[] = {"offline", "busy", "broken", "nonsense", "html"};
    for (int i = 0; i < 5; i++) {
        p = scan(argv[1], bad[i], net, &j);
        ok(find(p, "SCAN_INCOMPLETE") && !find(p, "KNOWN_VULNERABILITY") && strstr(buf_str(&j), "\"complete\":false"), bad[i]);
        ok(asked <= 6 && (strcmp(bad[i], "busy") == 0) == (slept > 0), "it does not insist");
    }
    p = scan(argv[1], "busy once", net, &j);
    ok(!find(p, "SCAN_INCOMPLETE") && asked == 4 && slept == 3000, "it waits when told to");
    p = scan(argv[1], "pages", net, &j);
    ok(asked == 9, "all pages are read");

    p = scan(argv[1], "good", run, &j);
    ok(started == 1 && strstr(buf_str(&j), "\"not_checked\":[\"./hidden\"]"), "unknown programs are listed, not started");
    ok(strcmp(last_keyword, "\"git\"") == 0 && !find(p, "KNOWN_VULNERABILITY"), "records about curl are not about git");
    p = scan(argv[1], "good", flawed, &j);
    ok(asked == 1 && strstr(buf_str(&j), "\"CWE-79\":[\"CVE-2000-0001\""), "flaws of the same kind");
    p = scan(argv[1], "offline", plain, &j);
    ok(asked == 0 && strstr(buf_str(&j), "\"complete\":true"), "nothing to ask");
    printf("cve: %d checks, %d failed\n", checks, failed);
    return failed > 0;
}
