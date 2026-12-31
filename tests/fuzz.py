#!/usr/bin/env python3
"""Fuzzer. Usage: tests/fuzz.py FACTORY SECONDS [SEED [mutate|prove]]

Mutates the example programs and checks that no command crashes, that
formatting is idempotent, and that formatting preserves meaning (hashes).
Also writes random arithmetic functions with random contracts, and checks that
testing never refutes what `factory prove` calls proved.
Mutated programs run without grants, so they can only print.
Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License."""
import json, os, random, re, subprocess, sys, tempfile, time
from pathlib import Path

factory = os.path.abspath(sys.argv[1])
seconds = float(sys.argv[2])
rng = random.Random(int(sys.argv[3]) if len(sys.argv) > 3 else 1)
share = {"mutate": 0.0, "prove": 1.0}[sys.argv[4]] if len(sys.argv) > 4 else 0.5
root = Path(__file__).resolve().parent.parent
corpus = [p.read_text() for p in [*sorted(root.glob("tests/*.fact")), *sorted(root.glob("examples/**/*.fact"))]]
corpus += re.split(r"=== \w+\n", (root / "tests/diagnostics.txt").read_text())[1:]
TOKEN = re.compile(r'"(?:[^"\\\n]|\\.)*"|//[^\n]*|\w+|\s+|[^\w\s]')
pool = [t for text in corpus for t in TOKEN.findall(text) if not t.isspace()]
env = dict(os.environ, ASAN_OPTIONS="detect_leaks=0")


SWAPS = [["+", "-", "*", "/", "%"], ["<", ">"], ["true", "false"], ["break", "continue"], ["min", "max"],
         ["requires", "ensures"], ["lower", "upper"], ["push", "set"], ["reverse", "sort_int"], ["Leaf", "Node"]]
INTS = ["0", "1", "2", "-1", "7", "100", "9223372036854775807", "-9223372036854775808"]


def tweak(toks):
    """A change that usually keeps the program well typed."""
    spots = [i for i, t in enumerate(toks) if t.isdigit() or t[0] == '"' or any(t in s for s in SWAPS)]
    if not spots:
        return
    i = rng.choice(spots)
    t = toks[i]
    if t.isdigit():
        toks[i] = rng.choice(INTS)
    elif t[0] == '"':
        toks[i] = rng.choice(['""', '"a"', '"[1, 2]"', '"\\u{0}é🙂"', '"{\\"left\\": 1, \\"right\\": null}"'])
    else:
        toks[i] = rng.choice(next(s for s in SWAPS if t in s))


def mutate(text):
    toks = TOKEN.findall(text)
    if rng.random() < 0.6:
        for _ in range(rng.choice([1, 2, 4])):
            tweak(toks)
        return "".join(toks)
    for _ in range(rng.choice([1, 1, 1, 2, 3, 8])):
        if not toks:
            break
        i = rng.randrange(len(toks))
        kind = rng.randrange(6)
        if kind == 0:
            del toks[i]
        elif kind == 1:
            toks[i] = rng.choice(pool)
        elif kind == 2:
            toks.insert(i, " " + rng.choice(pool) + " ")
        elif kind == 3:
            j = rng.randrange(len(toks))
            toks[i], toks[j] = toks[j], toks[i]
        elif kind == 4:
            del toks[i : i + rng.randrange(1, 12)]
        else:
            toks[i:i] = toks[i : i + rng.randrange(1, 12)]
    return "".join(toks)


def expression(depth, names):
    if depth == 0 or rng.random() < 0.25:
        return rng.choice(names + ["0", "1", "2", "3", "-1", "7", "10"])
    a, b = expression(depth - 1, names), expression(depth - 1, names)
    kind = rng.randrange(9)
    if kind < 5:
        return f"({a} {'+-*/%'[kind]} {b})"
    if kind == 5:
        return f"int.min({a}, {b})"
    if kind == 6:
        return f"int.max({a}, {b})"
    if kind == 7:
        return f"int.abs({a})"
    return f"-({a})"


def condition(depth, names):
    if depth and rng.random() < 0.4:
        op = rng.choice(["&&", "||"])
        return f"({condition(depth - 1, names)} {op} {condition(depth - 1, names)})"
    if rng.random() < 0.1:
        return f"!({condition(0, names)})"
    return f"{expression(1, names)} {rng.choice(['<', '<=', '>', '>=', '==', '!='])} {expression(1, names)}"


def statements(depth, names, mutable, indent):
    out, pad = [], "    " * indent
    for _ in range(rng.randrange(1, 4)):
        kind = rng.randrange(8)
        if kind < 3 or depth == 0:
            out.append(f"{pad}set {rng.choice(mutable)} = {expression(2, names)};")
        elif kind < 5:
            out.append(f"{pad}if {condition(1, names)} {{")
            out += statements(depth - 1, names, mutable, indent + 1)
            if rng.random() < 0.5:
                out.append(f"{pad}}} else {{")
                out += statements(depth - 1, names, mutable, indent + 1)
            out.append(f"{pad}}}")
        elif kind == 5:
            i = f"i{rng.randrange(10**9)}"
            out.append(f"{pad}for {i} in int.range({rng.randrange(-2, 3)}, {rng.choice(names + ['3'])})")
            if rng.random() < 0.6:
                out.append(f"{pad}    invariant {condition(0, names)}")
            out.append(f"{pad}{{")
            out += statements(depth - 1, names + [i], mutable, indent + 1)
            if rng.random() < 0.3:
                out.append(f"{pad}    if {condition(0, names + [i])} {{ {rng.choice(['break', 'continue'])}; }}")
            out.append(f"{pad}}}")
        elif kind == 6:
            out.append(f"{pad}if {condition(0, names)} {{ return {expression(1, names)}; }}")
        else:
            out.append(f"{pad}match pick({expression(1, names)}) {{ None => {{ set {rng.choice(mutable)} = {expression(1, names)}; }}")
            v = f"v{rng.randrange(10**9)}"
            out.append(f"{pad}Some({v}) => {{ set {rng.choice(mutable)} = {expression(1, names + [v])}; }} }}")
    return out


def random_program():
    fns = ["fn pick(n: Int) -> Option<Int>\n    ensures result == None || result == Some(n - 1)\n"
           "{\n    if n > 3 && n < 1000 { return Some(n - 1); }\n    return None;\n}"]
    for k in range(6):
        names = ["a", "b"]
        req = [f"    requires {n} >= {rng.choice([-20, -3, 0, 1])} && {n} <= {rng.choice([1, 4, 30])}" for n in names if rng.random() < 0.9]
        if rng.random() < 0.3:
            req.append(f"    requires {condition(1, names)}")
        body = statements(2, names + ["x", "y"], ["x", "y"], 1)
        fns.append(f"fn f{k}(a: Int, b: Int) -> Int\n" + "\n".join(req) +
                   f"\n    ensures {condition(1, names + ['result'])}\n{{\n    var x: Int = {expression(1, names)};\n"
                   f"    var y: Int = {expression(1, names)};\n" + "\n".join(body) + f"\n    return {expression(1, names + ['x', 'y'])};\n}}")
    return "\n\n".join(fns) + "\n"


def run(*args):
    r = subprocess.run([factory, *args], capture_output=True, env=env, timeout=60, stdin=subprocess.DEVNULL)
    return r.returncode, r.stdout, r.stderr


def report(what, text, detail=b""):
    print(f"FAIL {what}\n--- input\n{text}\n--- detail\n{detail.decode(errors='replace')[-3000:]}")
    sys.exit(1)


def cross_check(path, text, cases):
    """What is proved must survive testing. Returns the number of proofs."""
    code, out, err = run("prove", "--json", path)
    if code not in (0, 1) or err:
        report(f"prove status {code}", text, err)
    proved = {d["name"] for d in json.loads(out)["declarations"] if d["status"] == "proved"}
    code, out, err = run("test", "--json", "--cases", str(cases), path)
    if code not in (0, 1) or err:
        report(f"test status {code}", text, err)
    for t in json.loads(out)["tests"]:
        name = t["name"] if t["kind"] == "contract" else "test:" + t["name"]
        if t["status"] == "fail" and name in proved and t["fault"]["kind"] not in ("step_limit", "memory_limit", "call_depth"):
            report(f"`{name}` was proved, but testing refutes it", text, json.dumps(t).encode())
    return len(proved)


runs = valid = proofs = 0
end = time.time() + seconds
with tempfile.TemporaryDirectory() as tmp:
    path = os.path.join(tmp, "x.fact")
    again = os.path.join(tmp, "y.fact")
    while time.time() < end:
        if rng.random() < share:
            text = random_program()
            Path(path).write_text(text)
            code, out, err = run("check", "--json", path)
            if code != 0:
                report("a generated program does not check", text, out + err)
            proofs += cross_check(path, text, 300)
            continue
        text = mutate(rng.choice(corpus))
        Path(path).write_text(text)
        runs += 1
        code, out, err = run("check", "--json", path)
        if code not in (0, 1) or err:
            report(f"check status {code}", text, err)
        ok = json.loads(out)["ok"]
        code, out, err = run("fix", path)
        if code not in (0, 1) or b"Sanitizer" in err:
            report(f"fix status {code}", text, err)
        code, out, err = run("fmt", path)
        if code == 0:
            Path(again).write_bytes(out)
            c2, out2, err2 = run("fmt", again)
            if c2 != 0 or out2 != out:
                report("fmt is not idempotent", text, out + b"\n=====\n" + out2 + err2)
        elif code != 1:
            report(f"fmt status {code}", text, err)
        if ok:
            valid += 1
            h1, h2 = run("hash", path)[1], run("hash", again)[1]
            if json.loads(h1)["program_hash"] != json.loads(h2)["program_hash"]:
                report("fmt changed the program", text, out)
            cross_check(path, text, 20)
            for cmd in (["run", "--json", "--max-steps", "200000", path], ["ast", path]):
                code, out, err = run(*cmd)
                if code not in (0, 1, 2, 3) or err:
                    report(f"{cmd[0]} status {code}", text, err)
                json.loads(out)
                if b'"internal"' in out:
                    report("internal fault", text, out)
print(f"fuzz: {runs} programs, {valid} valid, {proofs} proofs of random functions, no failures")
