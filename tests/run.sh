#!/bin/sh
# Factory test suite. Usage: tests/run.sh path/to/factory
# Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
set -u
F=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
HERE=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
cd "$T" || exit 1
passed=0 failed=0

good() { passed=$((passed + 1)); }
bad() { failed=$((failed + 1)); printf 'FAIL %s\n' "$1"; [ $# -lt 2 ] || printf '     %s\n' "$2"; }

# run STATUS NAME COMMAND...: the exit status must match; output is kept in $out.
run() {
    want=$1 name=$2; shift 2
    out=$("$@" 2>&1); got=$?
    if [ "$got" = "$want" ]; then good; else bad "$name: status $got, wanted $want" "$out"; fi
}
# has NAME TEXT: the last output contains TEXT.
has() { case $out in *"$2"*) good ;; *) bad "$1: no '$2'" "$out" ;; esac; }
hasnt() { case $out in *"$2"*) bad "$1: has '$2'" "$out" ;; *) good ;; esac; }

# --- the standard library, and every example
run 0 stdlib-strict "$F" check --strict "$HERE/stdlib.fact"
run 0 stdlib "$F" test "$HERE/stdlib.fact"
for n in generics parallel proofs; do
    run 0 "$n-strict" "$F" check --strict "$HERE/$n.fact"
    run 0 "$n" "$F" test "$HERE/$n.fact"
done
for f in "$HERE"/../examples/*.fact "$HERE"/../examples/lib/*.fact; do
    n=$(basename "$f")
    run 0 "check $n" "$F" check --strict "$f"
    run 0 "test $n" "$F" test --cases 50 "$f"
done

# --- each diagnostic is reported for its snippet, and each has a snippet
echo 'fn one() -> Int { return 1; }' > a.fact
echo 'import t from "t.fact";' > cycle.fact
awk '/^=== /{f=$2".snip"; next} {print > f}' "$HERE/diagnostics.txt"
for s in *.snip; do
    code=${s%.snip}
    cp "$s" t.fact
    out=$("$F" check --json t.fact 2>&1)
    has "diagnostic $code" "\"code\":\"$code\""
done
for code in $("$F" explain | awk '{print $1}'); do
    [ -f "$code.snip" ] && good || bad "no snippet for $code"
done

# --- code in the documentation checks
awk -v dir="$T" '/^```factory$/{n++; on=1; next} /^```$/{on=0} on{print > (dir "/doc" n ".fact")}' "$HERE/../README.md" "$HERE/../docs/LANGUAGE.md"
for d in doc*.fact; do run 0 "$d" "$F" check --strict "$d"; done

# --- fixes and formatting
printf 'fn f(a: int) -> string {\n    let x = a + 1;\n    var t: Text = "n";\n    t = t + int.to_text(x)\n    return t;\n}\n' > fix.fact
run 0 fix "$F" fix fix.fact --write
run 0 fixed "$F" check --strict fix.fact
printf '// lead\nfn f( // p\n  a: Int) -> Int { // in\n  // one\n  if a > 0 { return 1; // two\n  } else { if a < 0 { return 2; } }\n  match Some(a) { // three\n  None => {} // four\n Some(_) => { /' > c.fact
printf '/ five\n } \n // six\n }\n return hole; // seven\n // eight\n}\n// nine\n' >> c.fact
run 0 fmt-comments "$F" fmt c.fact
printf '%s\n' "$out" > c2.fact
for w in lead p in one two three four five six seven eight nine; do has "comment $w" "// $w"; done
run 0 fmt-idempotent "$F" fmt --check c2.fact

# --- contracts and counterexamples
cat > worst.fact <<'EOF'
fn biggest(xs: List<Int>) -> Int
    requires list.length(xs) > 0
    ensures list.contains(xs, result)
{
    var best: Int = 0;
    for x in xs {
        set best = int.max(best, x);
    }
    return best;
}
EOF
run 1 counterexample "$F" test --json worst.fact
has smallest '"counterexample":{"xs":"[-1]"}'
has contract '"kind":"ensures_failed"'
first=$out
run 1 repeatable "$F" test --json worst.fact
[ "$out" = "$first" ] && good || bad "tests are not repeatable"

# --- proofs
run 0 proofs-proved "$F" prove "$HERE/proofs.fact"
run 0 parallel-proved "$F" prove "$HERE/parallel.fact" name
run 1 unproved "$F" prove "$HERE/unproved.fact"
hasnt unproved 'proved  '
has unproved '0 proved, 14 unknown'
has unproved 'relies on `breaks_promise`'
has unproved 'relies on `Odd`'
run 0 divide-proved "$F" prove "$HERE/../examples/divide.fact" divide

# --- the cache skips what did not change, and only that
cp "$HERE/proofs.fact" cached.fact
run 0 cache-fill "$F" test --cache "$T/cache" cached.fact
hasnt cache-fill unchanged
run 0 cache-hit "$F" test --cache "$T/cache" cached.fact
has cache-hit 'pass         sum_to (unchanged)'
sed 's/value <= 100/value <= 99/' cached.fact > c3.fact
run 0 cache-miss "$F" test --cache "$T/cache" c3.fact
has cache-miss 'pass         sum_to (unchanged)'
hasnt cache-miss 'average is between (unchanged)'
run 0 cache-prove "$F" prove --cache "$T/cache" cached.fact
hasnt cache-prove unchanged
run 0 cache-proved "$F" prove --cache "$T/cache" cached.fact
has cache-proved 'proved   half (unchanged)'
sed 's/set best = int.max(best, x)/set best = x/; s/var best: Int = 0/var best: Int = list.at(xs, 0)/' worst.fact > ok.fact
run 0 cache-pass "$F" test --cache "$T/cache" ok.fact
run 1 cache-no-failures "$F" test --cache "$T/cache" worst.fact
run 1 cache-no-failures-again "$F" test --cache "$T/cache" worst.fact

# --- faults
fault() { # NAME KIND BODY
    printf 'fn main(console: Console) -> Int {\n    %s\n    return list.length(int.range(0, 0));\n}\nfn deep(n: Int) -> Int { return 1 + deep(n + 1); }\nfn pos(n: Int) -> Int requires n > 0 { return n; }\ntype Pos = Int where value > 0;\n' "$3" > fault.fact
    run 3 "$1" "$F" run --json --max-steps 3000000 --max-memory 32 fault.fact
    has "$1" "\"kind\":\"$2\""
}
fault overflow overflow 'let x: Int = 9223372036854775807; console.print(console, int.to_text(x + 1));'
fault divide divide_by_zero 'let x: Int = 0; console.print(console, int.to_text(1 / x));'
fault index index_out_of_range 'console.print(console, list.at(["a"], 1));'
fault depth call_depth 'console.print(console, int.to_text(deep(0)));'
fault steps step_limit 'while true {}'
fault memory memory_limit 'var t: Text = "xxxxxxxxxxxxxxxx"; while true { set t = t ++ t; }'
fault range-memory memory_limit 'let xs: List<Int> = int.range(-9223372036854775808, 9223372036854775807); console.print(console, int.to_text(list.length(xs)));'
fault requires requires_failed 'let x: Int = 0; console.print(console, int.to_text(pos(x)));'
fault refine refinement_failed 'let x: Int = 0; let p: Pos = Pos(x); console.print(console, int.to_text(p.value));'
fault hole hole_reached 'hole "write me";'
fault expect expect_failed 'expect 1 + 1 == 3;'
has expect '"left":"2","right":"3"'
fault float float_range 'console.print(console, float.to_text(float.mul(1.0e300, 1.0e300)));'

# --- parallel tasks: the first failure by position wins, however long it takes
cat > par.fact <<'EOF'
fn work(n: Int, clock: Clock, random: Random, console: Console) -> Int {
    clock.sleep_ms(clock, (8 - n % 8) * 3);
    console.print(console, "task " ++ int.to_text(n) ++ " " ++ int.to_text(random.int(random, 0, 1000000)));
    return n * n;
}

fn slow_failure(n: Int, clock: Clock) -> Int {
    if n == 3 {
        clock.sleep_ms(clock, 60);
        return 10 / (n - 3);
    }
    if n > 3 {
        return list.at([1], n);
    }
    return n;
}

fn main(args: List<Text>, console: Console, clock: Clock, random: Random) -> Int {
    if list.length(args) > 0 {
        let ys: List<Int> = parallel slow_failure(n, clock) for n in int.range(0, 20);
        return list.length(ys);
    }
    let xs: List<Int> = parallel work(n, clock, random, console) for n in int.range(0, 20);
    parallel {
        let a: Int = work(100, clock, random, console);
        let b: Int = work(101, clock, random, console);
    }
    console.print(console, json.encode(xs) ++ int.to_text(a + b));
    return 0;
}
EOF
run 0 par "$F" run par.fact --allow-clock --allow-random --seed 9 --record par.jsonl
recorded=$out
has par 'task 0 '
has par '361]20201'
run 0 par-again "$F" run par.fact --allow-clock --allow-random --seed 9
[ "$out" = "$recorded" ] && good || bad "parallel output depends on scheduling"
run 0 par-replay "$F" replay par.fact par.jsonl
has par-replay "$recorded"
has par-replay 'same outcome'
for _ in 1 2 3; do
    run 3 par-fault "$F" run --json par.fact --allow-clock --allow-random -- fail
    has par-fault '"kind":"divide_by_zero"'
    has par-fault '"n":"3"'
    has par-fault '"function":"main"'
done
cat > nest.fact <<'EOF'
fn tree(depth: Int) -> Int {
    if depth == 0 {
        return 1;
    }
    let below: List<Int> = parallel tree(d) for d in [depth - 1, depth - 1, depth - 1];
    return list.at(below, 0) + list.at(below, 1) + list.at(below, 2);
}

fn spin(n: Int) -> Int {
    while n >= 0 {}
    return n;
}

fn main(args: List<Text>, console: Console) -> Int {
    if list.length(args) > 0 {
        let xs: List<Int> = parallel spin(n) for n in int.range(0, 4);
        return list.length(xs);
    }
    console.print(console, int.to_text(tree(6)));
    return 0;
}
EOF
run 0 nested "$F" run nest.fact
has nested 729
run 3 shared-limit "$F" run nest.fact --max-steps 300000 -- spin
has shared-limit step_limit

# a long chain of values is freed without recursion
cat > chain.fact <<'EOF'
enum Chain {
    End,
    Link(next: Chain),
}

fn main() -> Int {
    var c: Chain = Chain.End;
    for _ in int.range(0, 500000) {
        set c = Chain.Link(next: c);
    }
    return 0;
}
EOF
run 0 chain "$F" run chain.fact

# --- capabilities
mkdir -p box/in; echo inside > box/in/f.txt; echo outside > secret.txt; ln -s ../secret.txt box/link; ln -s .. box/up
cat > cap.fact <<'EOF'
fn main(args: List<Text>, console: Console, files: FileRead) -> Int {
    let r: Result<Text, Text> = file.read(files, list.at(args, 0));
    console.print(console, json.encode(r));
    return 0;
}
EOF
run 2 not-granted "$F" run cap.fact -- in/f.txt
has not-granted 'allow-read=DIR'
run 0 granted "$F" run cap.fact --allow-read=box -- in/f.txt
has granted 'inside'
for p in ../secret.txt "$T/secret.txt" in/../../secret.txt ./in/f.txt '' in//f.txt; do
    run 3 "escape '$p'" "$F" run cap.fact --allow-read=box -- "$p"
    has "escape '$p'" permission_denied
done
for p in link up/secret.txt; do
    run 0 "symlink $p" "$F" run cap.fact --allow-read=box -- "$p"
    hasnt "symlink $p" outside
    has "symlink $p" Err
done
cat > proc.fact <<'EOF'
fn main(args: List<Text>, console: Console, process: Process, env: Env) -> Int {
    let r: Result<ProcessOutput, Text> = process.run(process, args, "in", 1000);
    console.print(console, json.encode(r) ++ option.or(env.get(env, "SHOWN"), "-"));
    return 0;
}
EOF
export SHOWN=yes HIDDEN=no
run 0 process "$F" run proc.fact --allow-run=sh,sleep,nosuch --allow-env=SHOWN -- sh -c 'cat; echo ${SHOWN-unset} ${HIDDEN-unset} >&2; exit 4'
has process '{"Ok":{"exit_code":4,"stdout":"in","stderr":"yes unset\n"}}yes'
run 0 timeout "$F" run proc.fact --allow-run=sleep --allow-env=SHOWN -- sleep 20
has timeout 'timed out'
run 0 no-program "$F" run proc.fact --allow-run=nosuch --allow-env=SHOWN -- nosuch
has no-program 'No such file'
run 3 other-program "$F" run proc.fact --allow-run=sleep --allow-env=SHOWN -- sh -c true
run 3 other-variable "$F" run proc.fact --allow-run=true --allow-env=OTHER -- true

for e in 'Some(console) == Some(console)' '[console] == [console]' 'console == console' 'list.contains([], console)' 'json.encode(console) == ""'; do
    echo "fn main(console: Console) -> Int { expect $e; return 0; }" > hold.fact
    run 1 "capability in $e" "$F" check hold.fact
done

# --- HTTP
cat > net.fact <<'EOF'
fn main(args: List<Text>, console: Console, net: Net) -> Int {
    var headers: Map<Text, Text> = map.empty();
    set headers = map.set(headers, list.at(args, 2), "v1");
    let request: HttpRequest = HttpRequest(
        method: list.at(args, 0),
        url: list.at(args, 1),
        headers: headers,
        body: "ping",
        timeout_ms: 1500,
    );
    match net.request(net, request) {
        Ok(reply) => {
            console.print(console, int.to_text(reply.status) ++ " " ++ reply.body);
            console.print(console, option.or(map.get(reply.headers, "x-many"), "-"));
        }
        Err(problem) => {
            console.print(console, "failed: " ++ problem);
        }
    }
    return 0;
}
EOF
run 2 net-not-granted "$F" run net.fact -- GET http://127.0.0.1/ X-A
for u in http://localhost.evil.test/ http://localhost@evil.test/ 'http://localhost\@evil.test/' http://evil.test#localhost/ http://localhost:1/ https://localhost:80/ ftp://localhost/ //localhost/ 'http://localhost /'; do
    run 3 "net '$u'" "$F" run --json net.fact --allow-net=localhost -- GET "$u" X-A
    out=$(printf '%s' "$out" | sed 's/"kind":"invalid_argument"/"kind":"permission_denied"/')
    has "net '$u'" '"kind":"permission_denied"'
done
for h in Host content-length Transfer-Encoding 'a b' 'a:b'; do
    run 3 "header '$h'" "$F" run net.fact --allow-net=localhost -- GET http://localhost/ "$h"
    has "header '$h'" invalid_argument
done
if command -v python3 > /dev/null && ls /usr/lib*/libcurl.so* /usr/lib/*/libcurl.so* > /dev/null 2>&1; then
    cat > server.py <<'EOF'
import http.server, time
class H(http.server.BaseHTTPRequestHandler):
    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length", 0))).decode()
        if self.path == "/slow":
            time.sleep(3)
        self.send_response(302 if self.path == "/move" else 200)
        self.send_header("Location", "http://localhost:1/")
        self.send_header("X-Many", "one")
        self.send_header("X-Many", "two")
        self.end_headers()
        text = f"{self.command} {self.path} {body} {self.headers.get('X-A')} {self.headers.get('Content-Type')}"
        self.wfile.write(b"\xff" if self.path == "/bad" else text.encode())
    do_GET = do_POST
    def log_message(self, *a): pass
s = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
s.daemon_threads = True
print(s.server_port, flush=True)
s.serve_forever()
EOF
    python3 -I server.py > port 2> /dev/null &
    server=$!
    trap 'kill $server 2> /dev/null; rm -rf "$T"' EXIT
    for _ in 1 2 3 4 5 6 7 8 9 10; do [ -s port ] || sleep 0.2; done
    at=127.0.0.1:$(cat port)
    run 0 net-post "$F" run net.fact --allow-net=$at --record net.jsonl -- POST "http://$at/a/../b?q=1" X-A
    has net-post '200 POST /a/../b?q=1 ping v1 None'
    has net-post 'one, two'
    run 0 net-redirect "$F" run net.fact --allow-net=$at -- POST "http://$at/move" X-A
    has net-redirect '302 POST'
    run 0 net-timeout "$F" run net.fact --allow-net=$at -- POST "http://$at/slow" X-A
    has net-timeout 'failed: '
    run 0 net-not-text "$F" run net.fact --allow-net=$at -- POST "http://$at/bad" X-A
    has net-not-text 'not valid UTF-8'
    kill $server
    run 0 net-replay "$F" replay net.fact net.jsonl
    has net-replay '200 POST /a/../b?q=1 ping v1 None'
fi

# --- recording and replay
cat > rec.fact <<'EOF'
fn main(args: List<Text>, console: Console, clock: Clock, random: Random, files: FileWrite) -> Int {
    console.print(console, int.to_text(clock.now_ms(clock)) ++ int.to_text(random.int(random, 0, 1000000000)));
    let w: Result<Unit, Text> = file.write(files, "made.txt", list.at(args, 0));
    console.print(console, json.encode(w));
    return 5;
}
EOF
run 5 record "$F" run rec.fact --allow-clock --allow-random --allow-write=box --record j.jsonl -- hey
recorded=$out
[ "$(cat box/made.txt)" = hey ] && good || bad "file was not written"
rm box/made.txt
run 5 replay "$F" replay rec.fact j.jsonl
has replay "$recorded"
has replay 'same outcome'
[ -e box/made.txt ] && bad "replay wrote a file" || good
run 2 journal-exists "$F" run rec.fact --allow-clock --allow-random --allow-write=box --record j.jsonl -- hey
sed 's/made/other/' rec.fact > rec2.fact
run 2 changed "$F" replay rec2.fact j.jsonl
run 3 diverged "$F" replay --allow-changed rec2.fact j.jsonl
has diverged replay_diverged
head -c 300 j.jsonl > cut.jsonl
run 3 cut-journal "$F" replay rec.fact cut.jsonl

# --- queries and edits
cp "$HERE/../examples/sort.fact" e.fact
run 0 symbols "$F" query e.fact symbols
has symbols '"id":"insert","kind":"fn"'
run 0 refs "$F" query e.fact refs insert
has refs '"node":"sort.body.1.body.0.value"'
run 0 impact "$F" query e.fact impact counts
has impact '"name":"sort"'
run 0 node "$F" query e.fact node sort.body.1.body.0.value
has node '"type":"List<Int>"'
hash=$(printf '%s' "$out" | sed 's/.*"hash":"\([0-9a-f]*\)".*/\1/')
run 0 at "$F" query e.fact at 8:20
has at 'insert(done, x)'
run 1 stale-edit "$F" edit e.fact --node sort.body.1.body.0.value --with 'done' --expect-hash 00 --write
run 1 ill-typed-edit "$F" edit e.fact --node sort.body.1.body.0.value --with 'x' --write
run 1 not-one-expression "$F" edit e.fact --node sort.body.1.body.0.value --with 'done); set done = (done' --write
cmp -s e.fact "$HERE/../examples/sort.fact" && good || bad "a refused edit changed the file"
run 0 edit "$F" edit e.fact --node sort.body.1.body.0.value --with 'list.push(done, x)' --expect-hash "$hash" --write
run 1 edit-caught "$F" test e.fact
has edit-caught 'contract sort'
run 0 insert "$F" edit e.fact --node sort.body.2 --before 'set done = list.sort_int(done);' --write
run 0 insert-right "$F" test e.fact
run 0 rename "$F" rename e.fact counts tally --write
run 0 renamed "$F" test e.fact
grep -q counts e.fact && bad "rename left a use behind" || good
printf 'fn f(a: Int, b: Int) -> Int {\n    return a * b;\n}\n' > prec.fact
run 0 precedence "$F" edit prec.fact --node f.body.0.value.left --with 'a + b' --write
grep -q 'return (a + b) \* b;' prec.fact && good || bad "edit changed precedence" "$(cat prec.fact)"

# --- hashes ignore comments and layout, and follow dependencies
closure() { "$F" hash "$1" | sed "s/.*{\"name\":\"$2\"[^}]*\"closure_hash\":\"\([0-9a-f]*\).*/\1/"; }
printf 'fn a() -> Int {\n    return 1;\n}\n\nfn b() -> Int {\n    return a();\n}\n' > h1.fact
printf '// note\nfn b()->Int{ return a(); }\nfn a() -> Int { return 1; }\n' > h2.fact
sed 's/1/2/' h1.fact > h3.fact
[ "$(closure h1.fact b)" = "$(closure h2.fact b)" ] && good || bad "layout changed a hash"
[ "$(closure h1.fact b)" != "$(closure h3.fact b)" ] && good || bad "a dependency did not change the hash"

# --- schemas
run 0 schema "$F" schema "$HERE/../examples/lib/orders.fact" total
has schema '"input_schema":{"type":"object","properties":{"order":{"$ref":"#/$defs/Order"}},"required":["order"]'
if command -v python3 > /dev/null; then
    printf '%s' "$out" | python3 -I -c 'import json,sys; json.load(sys.stdin)' && good || bad "schema is not JSON"
    for c in "ast e.fact" "hash e.fact" "query e.fact symbols" "check --json worst.fact" "test --json worst.fact"; do
        "$F" $c | python3 -I -c 'import json,sys; json.load(sys.stdin)' && good || bad "$c is not JSON"
    done
fi

# --- the MCP server
mkdir -p served; cp worst.fact served/w.fact; ln -s ../secret.txt served/out.fact
mcp() { (cd served && printf '%s\n' "$@" | "$F" mcp); }
out=$(mcp '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18"}}' \
    '{"jsonrpc":"2.0","method":"notifications/initialized"}' \
    '{"jsonrpc":"2.0","id":"two","method":"tools/list"}' \
    '{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"test","arguments":{"file":"w.fact"}}}' \
    '{"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"check","arguments":{"file":"out.fact"}}}' \
    '{"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"check","arguments":{"file":"../secret.txt"}}}' \
    '{"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"edit","arguments":{"file":"w.fact","node":"biggest.body.0.value","action":"with","text":"list.at(xs, 0)"}}}' \
    '{"jsonrpc":"2.0","id":7,"method":"tools/call","params":{"name":"test","arguments":{"file":"w.fact"}}}' \
    '{"jsonrpc":"2.0","id":8,"method":"nope"}' 'garbage')
[ "$(printf '%s\n' "$out" | wc -l)" = 9 ] && good || bad "mcp: wrong number of replies" "$out"
has mcp-init '"protocolVersion":"2025-06-18"'
has mcp-list '"name":"prove"'
has mcp-test 'ensures_failed'
[ "$(printf '%s\n' "$out" | grep -c 'inside the served folder')" = 2 ] && good || bad "mcp: a file outside was served"
has mcp-edit '\"written\":true'
has mcp-fixed '\"failed\":0'
has mcp-method '"code":-32601'
has mcp-parse '"code":-32700'
if command -v python3 > /dev/null; then
    printf '%s\n' "$out" | python3 -I -c 'import json,sys; [json.loads(l) for l in sys.stdin]' && good || bad "mcp output is not JSON"
fi

# --- hostile input
i=0; deep=; while [ $i -lt 5000 ]; do deep="$deep("; i=$((i + 1)); done
echo "fn f() -> Int { return $deep" > deep.fact
run 1 deep-nesting "$F" check deep.fact
printf 'fn f() -> Text { return "\377"; }\n' > utf.fact
run 1 bad-utf8 "$F" check utf.fact
: > empty.fact
run 0 empty "$F" check --strict empty.fact
run 2 usage "$F" nonsense
run 2 missing-file "$F" check nosuch.fact

printf '%d passed, %d failed\n' "$passed" "$failed"
[ "$failed" = 0 ]
