#!/usr/bin/env python3
"""Fuzzer. Usage: tests/fuzz.py FACTORY SECONDS [SEED [mutate|prove|loops|native]]

Mutates the example programs and checks that no command crashes, that
formatting is idempotent, and that formatting preserves meaning (hashes).
Also writes random arithmetic functions with random contracts, and checks that
testing never refutes what `factory prove` calls proved. Some of the functions
loop over so few states that running for long means running forever, which a
proof must have ruled out. Native programs must do exactly what the interpreter
does.
Mutated programs run without grants, so they can only print.
Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License."""
import json, os, random, re, subprocess, sys, tempfile, time
from pathlib import Path

factory = os.path.abspath(sys.argv[1])
seconds = float(sys.argv[2])
rng = random.Random(int(sys.argv[3]) if len(sys.argv) > 3 else 1)
mode = sys.argv[4] if len(sys.argv) > 4 else None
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


def clamp(e):
    return f"int.max(-40, int.min(40, {e}))"


def looping_program():
    """Loops over two variables from -40 to 40, and recursion over one."""
    fns = []
    for k in range(5):
        names = ["x", "y", "n"]
        cond = condition(1, names)
        body = []
        for _ in range(rng.randrange(1, 4)):
            v = rng.choice(["x", "y"])
            change = clamp(rng.choice([f"{v} - {rng.randrange(0, 4)}", f"{v} + {rng.randrange(0, 4)}", f"{v} / 2", expression(1, names)]))
            line = f"        set {v} = {change};"
            body.append(f"        if {condition(0, names)} {{\n    {line}\n        }}" if rng.random() < 0.4 else line)
        if rng.random() < 0.2:
            body.append(f"        if {condition(0, names)} {{ break; }}")
        extra = f"\n        invariant {condition(0, names)}" if rng.random() < 0.3 else ""
        extra += f"\n        decreases {expression(1, names)}" if rng.random() < 0.3 else ""
        fns.append(f"fn loop{k}(n: Int) -> Int\n    requires n >= -40 && n <= 40\n    ensures result >= -40\n{{\n"
                   f"    var x: Int = n;\n    var y: Int = {rng.randrange(-9, 30)};\n    while {cond}{extra}\n    {{\n"
                   + "\n".join(body) + "\n    }\n    return x;\n}")
        smaller = rng.choice(["n - 1", "n / 2", "n - 3", "n % 7", clamp(expression(1, ["n"]))])
        measure = f"\n    decreases {expression(1, ['n'])}" if rng.random() < 0.3 else ""
        fns.append(f"fn deep{k}(n: Int) -> Int\n    requires n >= {rng.choice([-40, 0])} && n <= 40\n    ensures result == 1{measure}\n{{\n"
                   f"    if {condition(0, ['n'])} {{ return 1; }}\n    return deep{k}({smaller});\n}}")
    return "\n\n".join(fns) + "\n"


def compare_native(path, text, tmp, tests=True):
    """The interpreter and a native program must agree, to the last step."""
    exe = os.path.join(tmp, "native")
    limits = ["--json", "--max-steps", "300000", "--max-memory", "64"]
    done = 0
    for build, interpret in ((["build", path, "--output", exe, *limits], ["run", path, *limits]),
                             (["build", path, "--output", exe, "--tests"], ["test", "--json", "--cases", "30", path]))[: 1 + tests]:
        code, out, err = run(*build)
        if code == 1 and b"no `main` function" in err:
            continue
        if code != 0:
            report(f"build status {code}", text, out + err)
        want = run(*interpret)
        args = ["--json", "--cases", "30"] if "--tests" in build else []
        r = subprocess.run([exe, *args], capture_output=True, timeout=60, stdin=subprocess.DEVNULL)
        if (r.returncode, r.stdout, r.stderr) != want:
            report("a native program differs from the interpreter", text, b"native:\n" + r.stdout + r.stderr + b"\ninterpreter:\n" + want[1] + want[2])
        done += 1
    return done


def with_main(text):
    arg = lambda: f"same({rng.randrange(-3, 5)})"  # hides the value from the checker
    calls = "".join(f"    console.print(console, int.to_text(f{k}({arg()}, {arg()})));\n" for k in rng.sample(range(6), 6))
    return text + f"\nfn same(n: Int) -> Int {{\n    return n;\n}}\n\nfn main(console: Console) -> Int {{\n{calls}    return 0;\n}}\n"


def run(*args):
    r = subprocess.run([factory, *args], capture_output=True, env=env, timeout=60, stdin=subprocess.DEVNULL)
    return r.returncode, r.stdout, r.stderr


def report(what, text, detail=b""):
    print(f"FAIL {what}\n--- input\n{text}\n--- detail\n{detail.decode(errors='replace')[-3000:]}")
    sys.exit(1)


def cross_check(path, text, cases, finite=False):
    """What is proved must survive testing. Returns the number of proofs."""
    code, out, err = run("prove", "--json", path)
    if code not in (0, 1) or err:
        report(f"prove status {code}", text, err)
    answer = json.loads(out)
    if answer["rejected_certificates"] or any("prover_mistake" in d for d in answer["declarations"]):
        report("the prover made a mistake", text, out)
    proved = {d["name"] for d in answer["declarations"] if d["status"] == "proved"}
    if finite:
        # The others may well run forever, so test the proved ones alone.
        text = "\n\n".join(f for f in text.split("\n\n") if f.split("(")[0][3:] in proved) + "\n"
        if not proved:
            return 0
        Path(path).write_text(text)
    limits = () if finite else ("step_limit", "memory_limit", "call_depth")
    code, out, err = run("test", "--json", "--cases", str(cases), path)
    if code not in (0, 1) or err:
        report(f"test status {code}", text, err)
    for t in json.loads(out)["tests"]:
        name = t["name"] if t["kind"] == "contract" else "test:" + t["name"]
        if t["status"] == "fail" and name in proved and t["fault"]["kind"] not in limits:
            report(f"`{name}` was proved, but testing refutes it", text, json.dumps(t).encode())
    return len(proved)


runs = valid = proofs = natives = 0
end = time.time() + seconds
with tempfile.TemporaryDirectory() as tmp:
    path = os.path.join(tmp, "x.fact")
    again = os.path.join(tmp, "y.fact")
    while time.time() < end:
        kind = mode or rng.choice(["mutate", "mutate", "prove", "loops", "native"])
        if kind != "mutate":
            text = looping_program() if kind == "loops" else random_program()
            if kind == "native":
                text = with_main(text)
            Path(path).write_text(text)
            code, out, err = run("check", "--json", path)
            codes = {d["code"] for d in json.loads(out)["diagnostics"] if d["severity"] == "error"}
            if codes - {"CONTRACT_VIOLATED"}:
                report("a generated program does not check", text, out + err)
            if codes:
                continue
            if kind == "native":
                natives += compare_native(path, text, tmp, tests=False)
            else:
                proofs += cross_check(path, text, 100 if kind == "loops" else 300, kind == "loops")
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
            if "native" in str(mode or "native") and rng.random() < 0.3:
                natives += compare_native(path, text, tmp)
print(f"fuzz: {runs} programs, {valid} valid, {proofs} proofs of random functions, {natives} native comparisons, no failures")
