#!/usr/bin/env python3
"""Compares maps with the dictionaries of Python. Usage: tests/maps_fuzz.py FACTORY SECONDS [SEED]

Random changes to maps from a few entries to many thousand, with keys in order,
in reverse and at random, and with an older copy that must stay as it was.
Copyright (c) 2027 Vern AllWorks LLC (vernallworks.com). MIT License."""
import json, os, random, subprocess, sys, tempfile, time

# What a step does: [0, first, step, count] sets keys, [1, ...] removes them, [2] keeps
# a copy, [3] goes back to it, [4, ...] looks keys up, [5] goes through JSON.
PROGRAM = """
record End {
    now: Map<KEY, Int>,
    kept: Map<KEY, Int>,
    found: List<Int>,
    keys: List<KEY>,
    sizes: List<Int>,
    same: Bool,
    copied: Bool,
}

fn play(steps: List<List<Int>>) -> End {
    var m: Map<KEY, Int> = map.empty();
    var kept: Map<KEY, Int> = map.empty();
    var found: List<Int> = [];
    var sizes: List<Int> = [];
    for s in steps {
        let kind: Int = list.at(s, 0);
        if kind == 2 { set kept = m; }
        if kind == 3 { set m = kept; }
        if kind == 5 {
            let back: Result<Map<KEY, Int>, Text> = json.decode(json.encode(m));
            set m = result.or(back, map.empty());
        }
        if list.length(s) == 4 {
            for i in int.range(0, list.at(s, 3)) {
                let k: KEY = key((list.at(s, 1) + i * list.at(s, 2)) % 1000003);
                if kind == 0 { set m = map.set(m, k, i); }
                if kind == 1 { set m = map.remove(m, k); }
                if kind == 4 { set found = list.push(found, option.or(map.get(m, k), -1)); }
            }
        }
        set sizes = list.push(sizes, map.length(m));
    }
    let copy: List<Map<KEY, Int>> = parallel through(x) for x in [m];
    return End(now: m, kept: kept, found: found, keys: map.keys(m), sizes: sizes, same: m == kept, copied: list.at(copy, 0) == m);
}

fn through(m: Map<KEY, Int>) -> Map<KEY, Int> {
    return m;
}
"""
TEXT_KEY = """fn key(n: Int) -> Text {
    if n % 3 == 0 { return int.to_text(n); }
    if n % 3 == 1 { return "a common start " ++ int.to_text(n); }
    return text.slice("é-", 0, n % 2) ++ int.to_text(n / 7);
}"""
INT_KEY = "fn key(n: Int) -> Int { return n - 500000; }"


def text_key(n):
    return str(n) if n % 3 == 0 else f"a common start {n}" if n % 3 == 1 else "é-"[: n % 2] + str(n // 7)


def script(rng):
    size, steps = rng.choice([5, 40, 300, 1100, 1500, 6000]), []
    for _ in range(rng.randrange(1, 14)):
        kind = rng.choice([0, 0, 0, 1, 1, 2, 3, 4, 5])
        if kind in (2, 3, 5):
            steps.append([kind])
        else:
            steps.append([kind, rng.randrange(1000003), rng.choice([1, 1, 2, 1000002, 7919, rng.randrange(1, 1000003)]), rng.randrange(size) + 1])
        if kind == 0 and rng.random() < 0.6:  # most of it is used again
            steps.append([rng.choice([1, 1, 4, 0]), *steps[-1][1:3], rng.randrange(steps[-1][3]) + 1])
    return steps


def expected(steps, key):
    m, kept, found, sizes = {}, {}, [], []
    for s in steps:
        if s[0] == 2:
            kept = dict(m)
        elif s[0] == 3:
            m = dict(kept)
        elif s[0] != 5:
            for i in range(s[3]):
                k = key((s[1] + i * s[2]) % 1000003)
                if s[0] == 0:
                    m[k] = i
                elif s[0] == 1:
                    m.pop(k, None)
                else:
                    found.append(m.get(k, -1))
        sizes.append(len(m))
    order = (lambda k: k.encode()) if key is text_key else None
    keys = sorted(m, key=order)
    return {"now": {str(k): m[k] for k in keys}, "kept": {str(k): kept[k] for k in sorted(kept, key=order)}, "found": found, "keys": keys, "sizes": sizes, "same": m == kept, "copied": True}


def main():
    factory, end = os.path.abspath(sys.argv[1]), time.time() + float(sys.argv[2])
    rng, count, largest = random.Random(int(sys.argv[3]) if len(sys.argv) > 3 else 1), 0, 0
    with tempfile.TemporaryDirectory() as folder:
        kinds = []
        for name, kind, source, key in (("int", "Int", INT_KEY, lambda n: n - 500000), ("text", "Text", TEXT_KEY, text_key)):
            with open(f"{folder}/{name}.fact", "w", encoding="utf-8") as out:
                out.write(PROGRAM.replace("KEY", kind) + source + "\n")
            server = subprocess.Popen([factory, "serve", f"{folder}/{name}.fact"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, encoding="utf-8")
            if not server.stdout.readline().startswith("ready"):
                sys.exit("FAIL the program does not load")
            kinds.append((server, key))
        while time.time() < end:
            steps = script(rng)
            for server, key in kinds:
                server.stdin.write(f'call\tplay\t{json.dumps({"steps": steps})}\t{{"max_steps": 100000000}}\n')
                server.stdin.flush()
                answer = json.loads(server.stdout.readline().rstrip("\n").split("\t")[-1] or "{}")
                want = expected(steps, key)
                got = answer.get("result")
                if got != want or list(got["now"]) != list(want["now"]) or list(got["kept"]) != list(want["kept"]):
                    wrong = answer if got is None else [k for k in want if got[k] != want[k]] or "order"
                    sys.exit(f"FAIL {str(wrong)[:1500]} after {steps}")
                count += 1
                largest = max(largest, *want["sizes"])
        for server, _ in kinds:
            server.stdin.close()
            server.wait()
    print(f"maps fuzz: {count} maps, the largest with {largest} entries, no differences")


if __name__ == "__main__":
    main()
