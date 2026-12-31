#!/usr/bin/env python3
"""Mutation fuzzer. Usage: tests/fuzz.py FACTORY SECONDS [SEED]

Mutates the example programs and checks that no command crashes, that
formatting is idempotent, and that formatting preserves meaning (hashes).
Mutated programs run without grants, so they can only print.
Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License."""
import json, os, random, re, subprocess, sys, tempfile, time
from pathlib import Path

factory = os.path.abspath(sys.argv[1])
seconds = float(sys.argv[2])
rng = random.Random(int(sys.argv[3]) if len(sys.argv) > 3 else 1)
root = Path(__file__).resolve().parent.parent
corpus = [p.read_text() for p in [root / "tests/stdlib.fact", *sorted(root.glob("examples/**/*.fact"))]]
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


def run(*args):
    r = subprocess.run([factory, *args], capture_output=True, env=env, timeout=60, stdin=subprocess.DEVNULL)
    return r.returncode, r.stdout, r.stderr


def report(what, text, detail=b""):
    print(f"FAIL {what}\n--- input\n{text}\n--- detail\n{detail.decode(errors='replace')[-3000:]}")
    sys.exit(1)


runs = valid = 0
end = time.time() + seconds
with tempfile.TemporaryDirectory() as tmp:
    path = os.path.join(tmp, "x.fact")
    again = os.path.join(tmp, "y.fact")
    while time.time() < end:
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
            for cmd in (["test", "--json", "--cases", "10", path], ["run", "--json", "--max-steps", "200000", path], ["ast", path]):
                code, out, err = run(*cmd)
                if code not in (0, 1, 2, 3) or err:
                    report(f"{cmd[0]} status {code}", text, err)
                json.loads(out)
                if b'"internal"' in out:
                    report("internal fault", text, out)
print(f"fuzz: {runs} programs, {valid} valid, no failures")
