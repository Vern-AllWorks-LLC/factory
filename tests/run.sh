#!/bin/sh
# Factory test suite. Usage: tests/run.sh path/to/factory [PART]
# The parts are language, effects, tools and native. They share nothing, and
# without a PART they all run, side by side.
# Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
set -u
F=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
HERE=$(cd "$(dirname "$0")" && pwd)
if [ $# -lt 2 ]; then
    R=$(mktemp -d) || exit 1
    trap 'rm -rf "$R"' EXIT
    for part in language effects tools native; do
        (sh "$HERE/run.sh" "$F" $part > "$R/$part" 2>&1; echo $? > "$R/$part.status") &
    done
    wait
    cat "$R/language" "$R/effects" "$R/tools" "$R/native"
    for part in language effects tools native; do [ "$(cat "$R/$part.status")" = 0 ] || exit 1; done
    exit 0
fi
PART=$2
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
cd "$T" || exit 1
cp "$HERE"/programs/* .
mkdir -p box/in; echo inside > box/in/f.txt; echo outside > secret.txt; ln -s ../secret.txt box/link; ln -s .. box/up
passed=0 failed=0

good() { passed=$((passed + 1)); }
bad() { failed=$((failed + 1)); printf 'FAIL %s\n' "$1"; [ $# -lt 2 ] || printf '     %s\n' "$2"; }

# run STATUS NAME COMMAND...: the exit status must match; output is kept in $out.
run() {
    want=$1 name=$2; shift 2
    out=$("$@" 2>&1); got=$?
    if [ "$got" = "$want" ]; then good; else bad "$name: status $got, wanted $want" "$out"; fi
}
skip() { printf 'SKIPPED %s\n' "$1"; }
# has NAME TEXT: the last output contains TEXT.
has() { case $out in *"$2"*) good ;; *) bad "$1: no '$2'" "$out" ;; esac; }
hasnt() { case $out in *"$2"*) bad "$1: has '$2'" "$out" ;; *) good ;; esac; }

if [ "$PART" = language ]; then

# --- the standard library, and every example
run 0 stdlib-strict "$F" check --strict "$HERE/stdlib.fact"
run 0 stdlib "$F" test "$HERE/stdlib.fact"
for n in generics parallel proofs endings bytes values library; do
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
    case $code in KNOWN_VULNERABILITY | SCAN_INCOMPLETE) continue ;; esac # in cve_test.c
    [ -f "$code.snip" ] && good || bad "no snippet for $code"
done

# --- the security scan: findings, what it leaves alone, and decisions
for f in "$HERE"/../samples/*/*.fact; do
    n=${f#"$HERE/../"}
    run 0 "check $n" "$F" check --strict "$f"
    run 0 "test $n" "$F" test --cases 50 "$f"
done
run 0 security-fine "$F" check --strict "$HERE/security.fact"
run 0 flaws "$F" check flaws.fact
[ "$(printf '%s\n' "$out" | grep -c ': security\[')" = "$(grep -c '// flaw' flaws.fact)" ] && good || bad "flaws: not all of them" "$out"
printf '%s\n' "$out" | sed -n 's/^flaws.fact:\([0-9]*\):.*: security\[\([A-Z_]*\)\].*/\1 \2/p' > found.txt
awk '/^ *\/\/ flaw /{code=$3; getline; while ($0 ~ /^ *\/\//) getline; print NR, code}' flaws.fact > wanted.txt
run 0 flaws-places diff found.txt wanted.txt
run 1 flaws-strict "$F" check --strict flaws.fact
run 0 flaws-json "$F" check --json flaws.fact
has flaws-json '"category":"security","cwe":"CWE-89"'
run 2 security-mode env FACTORY_SECURITY=paranoid "$F" check flaws.fact
printf 'fn main(console: Console) -> Int {\n    console.print(console, "<b>" ++ option.or(console.read_line(console), "") ++ "</b>");\n    return 0;\n}\n' > page.fact
out=$(echo '<i>' | "$F" run page.fact 2> /dev/null); has security-run-output '<b><i></b>'; hasnt security-run-quiet HTML_INJECTION
out=$(echo '<i>' | "$F" run page.fact 2>&1); has security-run 'security[HTML_INJECTION]'
run 0 security-fix-not-default "$F" fix page.fact --write
run 0 security-still "$F" check page.fact
has security-still HTML_INJECTION
run 0 security-fix-advanced env FACTORY_SECURITY=advanced "$F" fix page.fact --write
has security-fix-advanced 'applied 1 fix; 0 errors and 0 security findings left'
run 0 security-fixed "$F" check --strict page.fact
case $(uname -s) in MINGW* | MSYS*) root=C:/ ;; *) root=/ ;; esac # the shell of MSYS2 would replace a plain /
run 0 security-grant "$F" run stdout.fact --allow-read=$root
has security-grant 'opens far more'

# --- files stay out of reach of other users, also when the system would allow more
case $(uname -s) in
MINGW* | MSYS*) ;; # permissions come from the folder there
*)
    mode() { got=$(ls -ld "$2" | cut -c1-10); [ "$got" = "$3" ] && good || bad "mode of $1: $got, wanted $3"; }
    printf 'fn f()->Int { return 1; }\ntest "f" { expect f() == 1; }\n' > mode.fact
    cp mode.fact mode2.fact; chmod 640 mode.fact; chmod 755 mode2.fact
    for f in mode mode2; do run 0 "$f" sh -c 'umask 0; "$1" fmt "$2" --write' sh "$F" $f.fact; done
    mode rewritten mode.fact -rw-r-----
    mode rewritten-program mode2.fact -rwxr-xr-x
    run 0 mode-cache sh -c 'umask 0; "$1" test mode.fact --cache kept' sh "$F"
    mode cache-folder kept drwxr-xr-x
    for f in kept/*; do mode cache "$f" -rw-r--r--; done
    run 0 mode-journal sh -c 'umask 0; "$1" run stdout.fact --allow-read=. --record mode.jsonl' sh "$F"
    mode journal mode.jsonl -rw-------
    ;;
esac

# --- calls from other languages
run 0 call "$F" call "$HERE/embed/shop.fact" divide '{"a":7,"b":2}'
has call '"result":3'
run 3 call-fault "$F" call "$HERE/embed/shop.fact" divide '{"a":7,"b":0}'
run 2 call-unknown "$F" call "$HERE/embed/shop.fact" nothing
run 1 call-broken "$F" call "$HERE/diagnostics.txt" f
out=$(printf 'call\ttotal\t{"lines":[{"sku":"bolt","count":4}]}\nok\t25\n\nnonsense\ncall\ttotal\t{"lines":[{"sku":"bolt","count":4}]}\t\nerror\t"gone"\ncall\ttotal\t{"lines":[{"sku":"bolt","count":4}]}' | "$F" serve "$HERE/embed/shop.fact" | cut -f1-3)
for w in 'foreign	price	{"sku":"bolt"}' 'result	{"Ok":100}' 'fault	bad_request' 'result	{"Err":"gone"}' 'result	{"Err":"the caller went away"}'; do has "serve $w" "$w"; done

# --- code in the documentation checks
awk -v dir="$T" '/^```factory$/{n++; on=1; next} /^```$/{on=0} on{print > (dir "/doc" n ".fact")}' "$HERE/../README.md" "$HERE/../docs/LANGUAGE.md" "$HERE/../docs/EMBEDDING.md"
for d in doc*.fact; do run 0 "$d" "$F" check --strict "$d"; done

printf 'fn f(p: Text) -> Bool { return regex.matches(p, "a"); } fn main(args: List<Text>, console: Console) -> Int { console.print(console, bool.to_text(f(list.at(args, 0)))); return 0; }' > pattern.fact
run 0 pattern "$F" run pattern.fact -- '^(a+)+$'
run 3 pattern-malformed "$F" run pattern.fact -- '(a'
has pattern-malformed 'malformed at character 1: `(` is not closed'
run 3 pattern-steps "$F" run pattern.fact --max-steps=2000 -- '((a{1000}){1000}){1000}'

# --- habits from other languages: each gets an answer that says what to write
habit() { printf '%s\n' "$2" > habit.fact; out=$("$F" check habit.fact 2>&1); has "habit $1" "$3"; }
habit let-mut 'fn f() -> Int { let mut x: Int = 1; set x = 2; return x; }' 'declared with `var`'
habit arm-value 'fn f(r: Option<Int>) -> Bool { match r { Some(_) => true, None => false, } }' 'is written `return match'
habit arm-return 'fn f(r: Option<Int>) -> Bool { match r { Some(_) => return true, None => return false, } }' 'a branch is a block'
habit match-text 'fn f(c: Text) -> Int { match c { "a" => { return 1; } } return 0; }' 'needs a last branch `_`'
habit match-text-value 'fn f(c: Text) -> Int { return match c { "a" => 1, "b" => 2 }; }' 'needs a last branch `_`'
habit match-twice 'fn f(c: Text) -> Int { return match c { "a" => 1, "a" => 2, _ => 3 }; }' 'already matched above'
habit match-after 'fn f(c: Int) -> Int { return match c { _ => 3, 1 => 2 }; }' 'nothing can come after it'
habit match-kinds 'fn f(c: Int) -> Int { return match c { "a" => 3, _ => 2 }; }' 'expected Int, found Text'
habit match-variant 'fn f(c: Int) -> Int { return match c { Some(x) => 3, _ => 2 }; }' 'expected a number or `_`'
habit match-enum 'fn f(o: Option<Int>) -> Int { return match o { Some(n) => n, _ => 0 }; }' 'so that none is forgotten'
habit match-literal 'fn f(o: Option<Int>) -> Int { return match o { Some(n) => n, 1 => 0, None => 2 }; }' 'expected a variant of'
habit match-bool 'fn f(o: Bool) -> Int { return match o { true => 1, false => 0 }; }' 'use `if` for other values'
habit match-float 'fn f(o: Float) -> Int { return match o { _ => 1 }; }' 'not Float; use `if`'
printf 'fn f(o: Result<Int, Text>) -> Int { for i in [1] { return match o { Ok(n) => n, Err(e) => 0 }; } return 1; }\n' > unread.fact
run 0 unread-fix "$F" fix unread.fact --write
run 0 unread-fixed "$F" check --strict unread.fact
habit match-value 'fn f(r: Option<Int>) -> Int { return 1 + match r { Some(n) => n, None => 0 }; }' 'gives a value only right after'
habit method 'fn g() -> Result<Int, Text> { return Ok(1); } fn f() -> Bool { return g().is_err(); }' 'use `result.is_ok(x)`'
habit method-local 'fn f(r: Result<Int, Text>) -> Bool { return r.is_err(); }' 'use `result.is_ok(x)`'
hasnt habit-method-local 'result.is_err'
habit method-real 'fn f(xs: List<Int>) -> Int { return xs.length(); }' 'write `list.length(xs, ...)`'
habit option-value 'fn f(o: Option<Int>) -> Int { return o.value; }' 'option.or(x, fallback)'
habit forall 'fn f(xs: List<Int>) -> Int ensures (forall (i: Int) => i > 0) { return 1; }' 'every item'
habit forall-bare 'fn f(xs: List<Int>) -> Int ensures forall i: i > 0 { return 1; }' 'every item'
habit implies 'fn f(o: Option<Int>) -> Int ensures o != None ==> result > 0 { return 1; }' 'write `!(a) || (b)`'
habit implies-bare 'fn f(a: Bool) -> Int ensures a ==> result > 0 { return 1; }' 'write `!(a) || (b)`'
habit chain 'fn f(a: Int) -> Bool { return 1 < a < 3; }' 'comparisons do not chain'
habit import 'import json from "std/json.fact"; fn f() -> Text { return json.encode(1); }' 'part of the standard library'
hasnt habit-import DUPLICATE_NAME
printf 'import json from "std/json.fact";\nimport list from "../list.fact";\n\nfn f() -> Text { return json.encode(list.length([1])); }\n' > std.fact
run 0 habit-import-fix "$F" fix std.fact --write
run 0 habit-import-fixed "$F" check --strict std.fact
echo 'fn one() -> Int { return 1; }' > list.fact
habit import-own 'import list from "list.fact"; fn f() -> Int { return list.one(); }' 'choose another alias'
printf 'fn f(o: Option<Int>) -> Int {\n    match o { Some(n) => n, None => 0 }\n}\nfn g(o: Option<Int>) -> Bool { match o { Some(_) => return true, None => return false, } }\ntest "a" { expect f(Some(2)) == 2; expect g(None) == false; }\n' > value.fact
run 0 habit-value-fix "$F" fix value.fact --write
run 0 habit-value-check "$F" check --strict value.fact
run 0 habit-value-test "$F" test value.fact
habit value-else 'fn a(n: Int) -> Int { let x: Int = if n > 0 { 1 }; return x; }' 'needs an `else`'
habit value-block 'fn b(n: Int) -> Int { let x: Int = if n > 0 { 1 } else { let y: Int = n; expect y > 0; }; return x; }' 'has to leave with `return`'
habit value-self 'fn c(n: Int) -> Int { let x: Int = if n > 0 { x } else { 2 }; return x; }' 'no name `x`'
habit value-type 'fn d(n: Int) -> Int { let x: Int = if n > 0 { "a" } else { 2 }; return x; }' 'expected Int, found Text'
habit value-nested 'fn j(o: Option<Int>) -> Int { return match o { Some(n) => match o { Some(m) => m, None => n }, None => 0 }; }' 'too much for one statement'
habit value-missing 'fn f(o: Option<Int>) -> Int { return match o { Some(n) => n }; }' '`match` is missing: None'
habit match-condition 'fn f(o: Option<Int>) -> Option<Int> ensures match result { Some(n) => n > 0, None => true } { return o; }
fn g(o: Option<Int>) -> Int { return 1 + match o { }; }' 'option.or(result, 0)'
has habit-match-after 'gives a value only right after'
cp "$HERE/programs/promise.fact" promise.fact
run 1 prove-or "$F" prove promise.fact
[ "$(printf '%s\n' "$out" | awk '/^(proved|unknown) /{print $1, $2}' | sort | tr '\n' ' ')" = 'proved inside proved kept proved nested proved within unknown helped unknown wrong unknown wrong_result ' ] && good || bad "prove-or: other answers" "$out"
has prove-helper 'nothing is known here about the answer of `within`'
run 1 prove-helper-json "$F" prove promise.fact --json
has prove-helper-json '"hint":"nothing is known'
habit reserved 'fn f(unit: Text) -> Int { return 1; }' '`unit` (a reserved word) cannot be a name'
habit no-braces 'fn f(a: Int) -> Int { if a > 0 return 1; return 2; }' 'always in braces'
printf 'fn exists(xs: List<Int>, n: Int) -> Bool { return list.contains(xs, n); }\ntest "a" { expect exists([1], 1); let i: Int = 1; expect exists([i], i); }\n' > exists.fact
run 0 habit-exists "$F" test exists.fact
# what follows a zero in a name or path would be lost when formatting
printf '%s\n' 'import a from "a.fact\u{0}b";' 'test "c\u{0}d" { expect "x\u{0}y" != "x"; }' > zero.fact
run 1 zero-in-names "$F" fmt zero.fact
has zero-in-names 'a path in quotes cannot contain'
has zero-in-names 'a test name cannot contain'
hasnt zero-in-names '2:24'
printf '%s\n' "fn f() -> Text { let mut x: Text = 'say \"hi\"'; set x = x ++ 'it\\'s\\n' ++ ''; return x; }" 'test "f" { expect f() == "say \"hi\"it\u{27}s\n"; }' > quotes.fact
run 0 habit-quotes-fix "$F" fix quotes.fact --write
run 0 habit-quotes-test "$F" test quotes.fact
habit quote-open "fn f() -> Text { return 'a; }" 'text literals use double quotes'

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
run 1 counterexample "$F" test --json worst.fact
has smallest '"counterexample":{"xs":"[-1]"}'
has contract '"kind":"ensures_failed"'
first=$out
run 1 repeatable "$F" test --json worst.fact
[ "$out" = "$first" ] && good || bad "tests are not repeatable"
# The run that found it has no steps left, which must not stop the search for a smaller one.
cat > endless.fact <<'END'
fn endless(t: Text) -> Int
    ensures result >= 0
{
    while text.length(t) > 0 { }
    return 0;
}
END
run 1 reduce-after-limit "$F" test --json endless.fact
has reduce-after-limit '"kind":"step_limit"'
has reduce-after-limit '"counterexample":{"t":"\"a\""}'

# --- proofs
run 0 proofs-proved "$F" prove "$HERE/proofs.fact"
run 0 parallel-proved "$F" prove "$HERE/parallel.fact" name
run 1 unproved "$F" prove "$HERE/unproved.fact"
hasnt unproved 'proved  '
has unproved '0 proved, 21 unknown'
has unproved 'relies on `breaks_promise`'
has unproved 'relies on `Odd`'
run 1 endings-proved "$F" prove "$HERE/endings.fact"
has endings-proved '8 proved, 1 unknown'
sed 's/n == 2/n == -1/' "$HERE/proofs.fact" > broken.fact
run 1 relies "$F" prove broken.fact
has relies 'relies on `half`'
hasnt relies 'a mistake in the prover'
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

fi # language

if [ "$PART" = effects ]; then

# measures are checked when code runs, too
run 3 measure-call "$F" run measure.fact
has measure-call 'decreases_failed'
run 3 measure-loop "$F" run measure.fact -- loop
has measure-loop 'decreases_failed'

# --- deadlines
run 0 late "$F" run late.fact --allow-clock --record late.jsonl
has late '[1,null,2,null,0]'
has late '[0,null]'
hasnt late 'start 9'
recorded=$out
run 0 late-replay "$F" replay late.fact late.jsonl
has late-replay "$recorded"
has late-replay 'same outcome'
run 3 max-time "$F" run late.fact --allow-clock --max-time 250
has max-time time_limit
sed 's/within(clock, 100)/within(clock, 0)/' late.fact > zero.fact
run 3 zero-deadline "$F" run zero.fact --allow-clock
# waiting for input ends with the deadline, and a line that comes late is not lost
cat > wait.fact <<'EOF'
fn ask(console: Console) -> Option<Text> {
    return console.read_line(console);
}

fn main(console: Console, clock: Clock) -> Int {
    parallel within(clock, 150) {
        let early: Option<Option<Text>> = ask(console);
    }
    console.print(console, bool.to_text(early == None));
    console.print(console, option.or(console.read_line(console), "nothing"));
    console.print(console, option.or(console.read_line(console), "nothing"));
    console.print(console, bool.to_text(console.read_line(console) == None));
    return 0;
}
EOF
out=$({ sleep 0.6; printf 'first\r\nsecond'; } | "$F" run wait.fact --allow-clock 2>&1)
[ "$out" = "true
first
second
true" ] && good || bad "input and deadlines" "$out"

echo 'fn w(c: Clock) -> Int { parallel within(c, 5) { let a: Int = int.abs(1); } return a; }' > nooption.fact
run 1 deadline-needs-option "$F" check nooption.fact
has deadline-needs-option 'Option<Int>'

# --- parallel tasks: the first failure by position wins, however long it takes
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
run 0 nested "$F" run nest.fact
has nested 729
run 3 shared-limit "$F" run nest.fact --max-steps 300000 -- spin
has shared-limit step_limit

# a long chain of values is freed without recursion
run 0 chain "$F" run chain.fact

# --- capabilities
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
export SHOWN=yes HIDDEN=no
run 0 process "$F" run proc.fact --allow-run=sh,sleep,nosuch --allow-env=SHOWN -- sh -c 'cat; echo ${SHOWN-unset} ${HIDDEN-unset} >&2; exit 4'
has process '{"Ok":{"exit_code":4,"stdout":"in","stderr":"yes unset\n"}}yes'
run 0 timeout "$F" run proc.fact --allow-run=sleep --allow-env=SHOWN -- sleep 20
has timeout 'timed out'
run 0 no-program "$F" run proc.fact --allow-run=nosuch --allow-env=SHOWN -- nosuch
has no-program 'No such file'
run 3 other-program "$F" run proc.fact --allow-run=sleep --allow-env=SHOWN -- sh -c true
lost=0
for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22 23 24 25 26 27 28 29 30; do # it ends without reading its input
    "$F" run proc.fact --allow-run=true --allow-env=SHOWN -- true > /dev/null 2>&1 || lost=$((lost + 1))
done
[ $lost = 0 ] && good || bad "input that is not read: $lost of 30 runs failed"
run 3 other-variable "$F" run proc.fact --allow-run=true --allow-env=OTHER -- true

for e in 'Some(console) == Some(console)' '[console] == [console]' 'console == console' 'list.contains([], console)' 'json.encode(console) == ""'; do
    echo "fn main(console: Console) -> Int { expect $e; return 0; }" > hold.fact
    run 1 "capability in $e" "$F" check hold.fact
done

# --- HTTP
run 2 net-not-granted "$F" run net.fact -- GET http://127.0.0.1/ X-A
for u in http://localhost.evil.test/ http://localhost@evil.test/ 'http://localhost\@evil.test/' http://evil.test#localhost/ http://localhost:1/ https://localhost:80/ ftp://localhost/ //localhost/ 'http://localhost /'; do
    # MSYS2 would rewrite these arguments, which are not paths.
    run 3 "net '$u'" env MSYS2_ARG_CONV_EXCL='*' "$F" run --json net.fact --allow-net=localhost -- GET "$u" X-A
    out=$(printf '%s' "$out" | sed 's/"kind":"invalid_argument"/"kind":"permission_denied"/')
    has "net '$u'" '"kind":"permission_denied"'
done
for h in Host content-length Transfer-Encoding 'a b' 'a:b'; do
    run 3 "header '$h'" "$F" run net.fact --allow-net=localhost -- GET http://localhost/ "$h"
    has "header '$h'" invalid_argument
done
out=$("$F" run net.fact --allow-net=127.0.0.1:1 -- GET http://127.0.0.1:1/ X-A 2>&1)
case $out in *'libcurl is not installed'*) no_http=1 ;; *) no_http= ;; esac
if [ "$no_http" ] || ! command -v python3 > /dev/null; then
    skip "HTTP exchanges, which need libcurl and python3"
else
    python3 -I server.py > port 2> /dev/null &
    server=$!
    trap 'kill $server 2> /dev/null; rm -rf "$T"' EXIT
    n=0; while [ ! -s port ] && [ $n -lt 150 ]; do sleep 0.2; n=$((n + 1)); done
    at=127.0.0.1:$(cat port)
    run 0 net-post "$F" run net.fact --allow-net=$at --record net.jsonl -- POST "http://$at/a/b?q=1" X-A
    has net-post '200 POST /a/b?q=1 ping v1 None'
    has net-post 'one, two'
    run 0 net-redirect "$F" run net.fact --allow-net=$at -- POST "http://$at/move" X-A
    has net-redirect '302 POST'
    run 0 net-timeout "$F" run net.fact --allow-net=$at -- POST "http://$at/slow" X-A
    has net-timeout 'failed: '
    run 0 net-not-text "$F" run net.fact --allow-net=$at -- POST "http://$at/bad" X-A
    has net-not-text '200 /w=='
    cat > up.fact <<'EOF'
fn main(args: List<Text>, console: Console, net: Net, files: FileRead, out: FileWrite) -> Int {
    let request: HttpRequest = HttpRequest(
        method: "PUT",
        url: list.at(args, 0),
        headers: map.empty(),
        body: bytes.from_text(""),
        timeout_ms: 5000,
    );
    for i in int.range(0, 3000) {
        let _: Result<Unit, Text> = file.append(out, "big.txt", bytes.from_text(text.join(["line ", int.to_text(i), "\n"], "")));
    }
    let sent: Result<HttpResponse, Text> = net.upload(net, files, request, list.at(args, 1));
    match sent {
        Ok(reply) => {
            console.print(console, option.or(bytes.to_text(reply.body), "?"));
        }
        Err(problem) => {
            console.print(console, "failed: " ++ problem);
        }
    }
    return 0;
}
EOF
    run 0 upload "$F" run up.fact --allow-net=$at --allow-read=box --allow-write=box -- "http://$at/up" big.txt
    has upload "PUT 28890 $(python3 -c "import hashlib; print(hashlib.sha256(open('box/big.txt', 'rb').read()).hexdigest())")"
    run 0 upload-missing "$F" run up.fact --allow-net=$at --allow-read=box --allow-write=box -- "http://$at/up" none.txt
    has upload-missing 'failed: none.txt: No such file'
    run 3 upload-outside "$F" run up.fact --allow-net=$at --allow-read=box --allow-write=box -- "http://$at/up" ../secret.txt
    run 0 stream-strict "$F" check stream.fact
    run 0 stream "$F" run stream.fact --allow-net=$at --record stream.jsonl -- "http://$at/ticks"
    has stream 'started 200'
    has stream 'finished after 4'
    # a small response after the loop: started, four chunks, finished
    has stream '6'
    run 7 stream-leave "$F" run stream.fact --allow-net=$at -- "http://$at/ticks" x
    hasnt stream-leave 'tick 2'
    run 0 stream-refused "$F" run stream.fact --allow-net=127.0.0.1:1 -- "http://127.0.0.1:1/"
    has stream-refused 'failed: '
    mkdir added; there=$at
    add() { want=$1 name=$2; shift 2; out=$(cd added && "$F" add "$@" 2>&1); got=$?; [ "$got" = "$want" ] && good || bad "add $name: status $got, wanted $want" "$out"; }
    add 0 look "http://$there/pkg/shop-kit.fact"
    has add-look '"may_ask_for":["FileRead","Net"]'
    has add-look '"files":["shop-kit.fact","lib/tax.fact","lib/rate.fact"]'
    [ ! -e added/packages ] && good || bad "add: wrote without --write"
    add 0 write "http://$there/pkg/shop-kit.fact" shop --write
    has add-write '"state":"new"'
    printf '%s\n\ntest "tax" { expect shop.total(100) == 119; }\n' "$(printf '%s' "$out" | sed 's/.*"import":"\(import [^;]*;\)".*/\1/; s/\\"/"/g')" > added/main.fact
    run 0 add-use sh -c 'cd added && "$1" fmt main.fact --write && "$1" check --strict main.fact && "$1" test main.fact' sh "$F"
    has add-use '1 passed'
    run 0 add-project sh -c 'cd added && "$1" check .' sh "$F"
    has add-project 'ok: 1 file,'
    add 0 again "http://$there/pkg/shop-kit.fact" shop --write
    has add-again '"written":false,"state":"unchanged"'
    echo '// changed' >> added/packages/shop/lib/tax.fact
    add 0 changed "http://$there/pkg/shop-kit.fact" shop
    has add-changed '"state":"changed"'
    add 1 errors "http://$there/pkg/bad.fact"
    has add-errors TYPE_MISMATCH
    add 1 lost "http://$there/pkg/lost.fact"
    has add-lost 'status 404'
    add 1 outside "http://$there/pkg/out.fact"
    add 1 moved "http://$there/pkg/moved.fact"
    has add-moved 'give the address that it leads to'
    add 1 bytes "http://$there/pkg/bytes.fact"
    for u in http://example.com/a.fact https://example.com/a.txt 'https://example.com/a.fact?x' https://example.com/.fact https://example.com https://user@example.com/a.fact file:///etc/a.fact; do add 1 "$u" "$u"; done
    add 1 name "http://$there/pkg/shop-kit.fact" ../x --write
    [ "$(ls added/packages)" = shop ] && good || bad "add: something else was written"
    run 3 stream-not-granted "$F" run stream.fact --allow-net=localhost -- "http://$at/"
    has stream-not-granted permission_denied
    kill $server
    run 0 net-replay "$F" replay net.fact net.jsonl
    has net-replay '200 POST /a/b?q=1 ping v1 None'
    run 0 stream-replay "$F" replay stream.fact stream.jsonl
    has stream-replay 'finished after 4'
    has stream-replay 'same outcome'
fi

# --- functions of a host program: only that program can grant them
cat > guest.fact <<'EOF'
foreign fn price(host: Host, sku: Text) -> Result<Int, Text>;

fn main(host: Host) -> Int {
    return result.or(price(host, "a"), 9);
}
EOF
run 0 foreign "$F" check --strict guest.fact
run 2 foreign-not-granted "$F" run guest.fact
has foreign-not-granted 'only a host program'
echo 'foreign fn price(host: Host, sku: Text) -> Result<Int, Text> { return Ok(1); }' > body.fact
run 1 foreign-body "$F" check body.fact

# --- recording and replay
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

fi # effects

if [ "$PART" = tools ]; then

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
run 0 at "$F" query e.fact at 7:32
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

# --- a project of several files
mkdir -p proj/lib proj/node_modules proj/.hidden; echo 'broken (' > proj/node_modules/x.fact; echo 'broken (' > proj/.hidden/y.fact
echo 'record Price { cents: Int } fn add(a: Price, b: Price) -> Price { return Price(cents: a.cents + b.cents); }' > proj/lib/money.fact
echo 'import money from "money.fact"; fn total(xs: List<money.Price>) -> money.Price { var sum: money.Price = money.Price(cents: 0); for x in xs { set sum = money.add(sum, x); } return sum; }' > proj/lib/shop.fact
echo 'import shop from "lib/shop.fact"; import money from "lib/money.fact"; test "total" { expect shop.total([money.Price(cents: 1), money.add(money.Price(cents: 1), money.Price(cents: 2))]) == money.Price(cents: 4); }' > proj/main.fact
echo 'fn alone() -> Int { return 1; }' > proj/alone.fact
inside() { want=$1 name=$2; shift 2; out=$(cd proj && "$F" "$@" 2>&1); got=$?; [ "$got" = "$want" ] && good || bad "$name: status $got, wanted $want" "$out"; }
inside 0 folder-fmt fmt . --write
inside 0 folder-check check . --strict
has folder-check 'ok: 4 files, 0 with problems'
inside 0 folder-test test .
has folder-test 'pass         test total'
inside 0 folder-json check . --json
has folder-json '{"file":"lib/money.fact","result":{"ok":true'
inside 2 folder-none check node_modules/none
inside 0 project-refs query lib/money.fact refs add
has project-refs '"file":"main.fact"'
inside 0 project-impact query lib/money.fact impact add
has project-impact '{"file":"lib/shop.fact","name":"total"},{"file":"main.fact","name":"test:total"}'
inside 0 rename-dry rename lib/money.fact add plus
inside 0 rename-dry-kept test .
inside 0 rename-all rename ./lib/money.fact add plus --write
hasnt rename-all alone.fact
inside 0 rename-type rename lib/money.fact Price Money --write
inside 0 rename-checks check . --strict
[ "$(cat proj/*.fact proj/lib/*.fact | grep -c 'add(\|Price')" = 0 ] && good || bad "rename: old names are left"
cp -r proj proj.kept
inside 1 edit-breaks edit lib/money.fact --node plus --with 'fn plus(a: Money) -> Money { return a; }' --write
has edit-breaks 'files that import this one would break'
diff -r proj proj.kept > /dev/null && good || bad "a refused edit changed something"
cat > edits.json <<'X'
[{"file": "lib/money.fact", "node": "plus", "with": "fn plus(xs: List<Money>) -> Money { var n: Int = 0; for x in xs { set n = n + x.cents; } return Money(cents: n); }"},
 {"file": "lib/shop.fact", "node": "total", "with": "fn total(xs: List<money.Money>) -> money.Money { return money.plus(xs); }"},
 {"file": "lib/new.fact", "source": "fn one() -> Int { return 1; }"},
 {"file": "main.fact", "source": "import shop from \"lib/shop.fact\"; import money from \"lib/money.fact\"; test \"total\" { expect shop.total([money.Money(cents: 4)]) == money.Money(cents: 4); }"}]
X
sed 's/money.plus(xs)/money.pluss(xs)/' edits.json > wrong.json
inside 1 batch-wrong edit --batch ../wrong.json --write
has batch-wrong 'no function `pluss`'
diff -r proj proj.kept > /dev/null && good || bad "a refused batch changed something"
inside 0 batch-dry edit --batch ../edits.json
diff -r proj proj.kept > /dev/null && good || bad "a batch without --write changed something"
inside 0 batch edit --batch ../edits.json --write
inside 0 batch-checks check . --strict
has batch-checks 'ok: 5 files'
inside 0 batch-tests test .
ln -s ../../secret.txt proj/lib/link.fact; ln -s .. proj/up
for e in '{"file":"../x.fact","source":""}' '{"file":"lib/link.fact","source":""}' '{"file":"up/x.fact","source":""}' '{"file":"none/x.fact","source":""}' '{"file":"/tmp/x.fact","source":""}' '{"file":"a.txt","source":""}' '{"file":"main.fact"}' '{"file":"main.fact","node":"x","delete":true}' '{"file":"main.fact","node":"test:total","delete":true,"with":""}' '{}' '3'; do
    printf '[%s]' "$e" > one.json
    inside 1 "batch $e" edit --batch ../one.json --write
done
rm proj/lib/link.fact proj/up; [ ! -e x.fact ] && [ "$(cat secret.txt)" = outside ] && good || bad "a batch wrote outside the project"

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
[ "$(printf '%s\n' "$out" | grep -c '')" = 9 ] && good || bad "mcp: wrong number of replies" "$out"
has mcp-init '"protocolVersion":"2025-06-18"'
has mcp-list '"name":"prove"'
has mcp-test 'ensures_failed'
[ "$(printf '%s\n' "$out" | grep -c 'inside the served folder')" = 2 ] && good || bad "mcp: a file outside was served"
two=$(cp -r proj.kept/lib proj.kept/*.fact served/ && mcp '{"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"edit_files","arguments":{"edits":[{"file":"alone.fact","source":"fn alone() -> Int { return 2; }"}]}}}' '{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"rename","arguments":{"file":"lib/money.fact","old":"plus","new":"sum"}}}' '{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"check","arguments":{"file":"."}}}')
has mcp-edit '\"written\":true'
has mcp-fixed '\"failed\":0'
has mcp-method '"code":-32601'
has mcp-parse '"code":-32700'
out=$two
[ "$(printf '%s\n' "$out" | grep -c 'written\\":true')" = 2 ] && good || bad "mcp: edits of several files" "$out"
has mcp-folder 'lib/shop.fact'
if command -v python3 > /dev/null; then
    printf '%s\n' "$out" | python3 -I -c 'import json,sys; [json.loads(l) for l in sys.stdin]' && good || bad "mcp output is not JSON"
fi

fi # tools

if [ "$PART" = native ]; then

# --- native programs behave like the interpreter, to the last step
if ! command -v cc > /dev/null; then
    skip "native programs, which need a C compiler"
else
    same() { # NAME PROGRAM GRANTS ARGUMENTS
        run 0 "build $1" "$F" build "$2" --output "native-$1" --json --max-steps 3000000 --max-memory 32 $3
        interpreted=$("$F" run "$2" --json --max-steps 3000000 --max-memory 32 $3 -- $4 2>&1)
        native=$("./native-$1" $4 2>&1)
        [ "$native" = "$interpreted" ] && good || bad "native $1 differs" "$native
     $interpreted"
    }
    n=0
    for body in 'let x: Int = 9223372036854775807; console.print(console, int.to_text(x + 1));' \
        'let x: Int = 0; console.print(console, int.to_text(1 / x));' 'let x: Int = -9223372036854775808; console.print(console, int.to_text(-x));' \
        'console.print(console, list.at(["a"], 1));' 'console.print(console, int.to_text(deep(0)));' 'while true {}' \
        'var t: Text = "xxxxxxxxxxxxxxxx"; while true { set t = t ++ t; }' 'let x: Int = 0; console.print(console, int.to_text(pos(x)));' \
        'let x: Int = 0; let p: Pos = Pos(x); console.print(console, int.to_text(p.value));' 'hole "write me";' 'expect 1 + 1 == 3;' \
        'console.print(console, float.to_text(float.mul(1.0e300, 1.0e300)));' 'var i: Int = 0; while i < 9 invariant i < 4 { set i = i + 1; }' \
        'var i: Int = 3; while i != 0 decreases i { set i = i - 2; }' 'expect list.reverse([1, 2]) == [1, 2];'; do
        n=$((n + 1))
        printf 'fn main(console: Console) -> Int {\n    console.print(console, "begin");\n    %s\n    return 0;\n}\nfn deep(n: Int) -> Int { return 1 + deep(n + 1); }\nfn pos(n: Int) -> Int requires n > 0 ensures result > 1 { return n; }\ntype Pos = Int where value > 0;\n' "$body" > "fault$n.fact"
        same "fault$n" "fault$n.fact" "" ""
    done
    same chain chain.fact "" ""
    same measure measure.fact "" loop
    same nested nest.fact "" ""
    same par par.fact "--allow-clock --allow-random --seed=9" ""
    same par-fault par.fact "--allow-clock --allow-random --seed=9" fail
    same report "$HERE/../examples/report.fact" "--allow-read=$HERE/../examples" order.json
    same report-denied "$HERE/../examples/report.fact" "--allow-read=$HERE/../examples" ../README.md
    # wherever the steps end, the same place is reported
    for steps in 17 39 74 82 95 138; do
        "$F" build limits.fact --output native-limits --json --max-steps $steps
        [ "$(./native-limits)" = "$("$F" run limits.fact --json --max-steps $steps)" ] && good || bad "native differs after $steps steps"
    done
    # calls with many arguments, measures and contracts, also while a clock runs
    for limit in "--max-steps 2" "--max-steps 9" "--max-steps 31" "--max-steps 52" "--max-steps 88" "--max-steps 1000" "--max-steps 40 --max-time 60000"; do
        "$F" build calls.fact --output native-calls --json $limit
        [ "$(./native-calls)" = "$("$F" run calls.fact --json $limit)" ] && good || bad "native calls differ with $limit"
    done
    for t in stdlib generics parallel proofs endings bytes; do
        run 0 "build $t" "$F" build "$HERE/$t.fact" --tests --output "native-$t"
        [ "$("./native-$t" --json --seed 5)" = "$("$F" test "$HERE/$t.fact" --json --seed 5)" ] && good || bad "native tests of $t differ"
    done
    run 0 build-tests-fail "$F" build worst.fact --tests --output native-worst
    out=$(./native-worst) || true
    has native-worst '[-1]'
    run 2 native-not-granted "$F" build cap.fact
    run 0 native-cap "$F" build cap.fact --output native-cap
    run 2 native-refused ./native-cap in/f.txt
    has native-refused 'allow-read'
    run 2 native-no-more ./native-cap --allow-read=box in/f.txt
    run 0 emit-c "$F" build nest.fact --emit-c --output nest.c
    grep -q 'int main' nest.c && good || bad "no C source"
fi

fi # native

if [ "$PART" = tools ]; then

# --- the language server
if command -v python3 > /dev/null; then
    run 0 lsp python3 "$HERE/lsp_test.py" "$F"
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

fi # tools

printf '%s: %d passed, %d failed\n' "$PART" "$passed" "$failed"
[ "$failed" = 0 ]
