#!/usr/bin/env python3
"""Hostile JSON for the decoder. Usage: tests/json_fuzz.py FACTORY SECONDS [SEED]

Sends random and damaged JSON to a program that decodes it into every kind of
type. A decoder must refuse it or accept it, and never fault or crash; what it
accepts must survive being encoded and decoded again.
Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License."""
import json, os, random, subprocess, sys, tempfile, time

factory, seconds = os.path.abspath(sys.argv[1]), float(sys.argv[2])
rng = random.Random(int(sys.argv[3]) if len(sys.argv) > 3 else 1)
TYPES = ["Int", "Float", "Text", "Bool", "Unit", "Bytes", "Shape", "Thing", "Even", "List<Thing>", "Map<Text, Shape>", "Map<Int, Bytes>",
         "Option<Even>", "Result<Shape, Text>", "Result<Result<Int, Text>, Option<Thing>>"]
SOURCE = """record Thing { id: Int, name: Option<Text>, shape: Shape, more: List<Thing> }
enum Shape { Dot, Circle(radius: Float), Pair(left: Shape, right: Result<Even, Text>) }
type Even = Int where value % 2 == 0;
""" + "".join(f"""fn f{i}(t: Text) -> Bool {{
    let a: Result<{t}, Text> = json.decode(t);
    match a {{
        Ok(value) => {{
            let b: Result<{t}, Text> = json.decode(json.encode(value));
            expect b == Ok(value);
            return true;
        }}
        Err(problem) => {{ expect problem != ""; return false; }}
    }}
}}
""" for i, t in enumerate(TYPES))


def value(depth):
    kind = rng.randrange(12 if depth else 7)
    if kind == 0:
        return rng.choice([0, 1, -1, 2, 7, 10**18, 2**63 - 1, 2**63, -(2**63), 10**400, 1.5, -0.0, 1e308, 1e-320])
    if kind == 1:
        return rng.choice([True, False, None])
    if kind < 4:
        return rng.choice(["", "a", "Dot", "Zg==", "Zg=", "\0", "é🙂", "\ud800", "x" * rng.randrange(300)])
    if kind < 7:
        return rng.choice([{}, [], {"": 1}, {"Ok": 2}, {"Err": "e"}, {"Circle": {"radius": 1}}, {"1": "Zg=="}])
    if kind == 7:
        return [value(depth - 1) for _ in range(rng.randrange(5))]
    if kind < 10:
        t = {"id": value(0), "name": value(0), "shape": value(depth - 1), "more": [value(depth - 1)] if rng.random() < 0.3 else []}
        if rng.random() < 0.3:
            t.pop(rng.choice(list(t)))
        return t
    return {rng.choice(["", "Ok", "Err", "Pair", "Circle", "left", "right", "radius", "id", "1", "01", "\0"]): value(depth - 1) for _ in range(rng.randrange(4))}


def damage(s):
    for _ in range(rng.choice([0, 0, 1, 1, 2, 5])):
        i = rng.randrange(len(s) + 1)
        s = s[:i] + rng.choice(["", "{", "}", "[", "]", ",", ":", '"', "\\", "\\u", "\\ud83d", "0", "-", ".", "e", " ", "\0", "\x7f", "null", "é"]) + s[i + rng.randrange(3):]
    return s


with tempfile.TemporaryDirectory() as tmp:
    path = os.path.join(tmp, "f.fact")
    open(path, "w").write(SOURCE)
    p = subprocess.Popen([factory, "serve", path], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0"))
    first = p.stdout.readline()
    assert first.startswith(b"ready\t"), first
    end, sent, accepted = time.time() + seconds, 0, 0
    while time.time() < end:
        text = damage(json.dumps(value(3), ensure_ascii=rng.random() < 0.7))
        if rng.random() < 0.02:
            text = rng.choice(['[', '{"a":', '{"Ok":', '[{"":']) * rng.randrange(1, 400)
        n = rng.randrange(len(TYPES))
        call = f"call\tf{n}\t" + json.dumps({"t": text.encode("utf-8", "replace").decode()}) + "\t\n"
        p.stdin.write(call.encode())
        p.stdin.flush()
        answer = p.stdout.readline()
        sent += 1
        if not answer.startswith(b"result\t"):
            print(f"FAIL {TYPES[n]}: {text!r}\n{answer.decode()}\n{p.stderr.read().decode()[-3000:] if not answer else ''}")
            sys.exit(1)
        accepted += answer.startswith(b"result\ttrue")
    p.stdin.close()
    if p.wait(timeout=20) != 0:
        sys.exit("FAIL: the server did not end well")
print(f"json fuzz: {sent} texts, {accepted} accepted, no failures")
