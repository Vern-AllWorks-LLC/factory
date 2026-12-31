#!/usr/bin/env python3
"""Compares `match` and `if` that give a value with the statements they stand
for. Usage: tests/values_fuzz.py FACTORY SECONDS [SEED]

Each random function is written both ways. Interpreted and compiled, both must
give the same for many inputs, and the prover must say the same about both.
Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License."""
import os, random, re, subprocess, sys, tempfile, time

factory, rng = os.path.abspath(sys.argv[1]), random.Random(int(sys.argv[3]) if len(sys.argv) > 3 else 1)


def number(names, depth=1):
    if depth and rng.random() < 0.4:
        return f"({number(names, 0)} {rng.choice('+-')} {number(names, 0)})"
    return rng.choice([*names, str(rng.randrange(-3, 6))])


def condition(names):
    return f"{number(names)} {rng.choice(['<', '<=', '==', '!=', '>'])} {number(names)}"


def choice(names, give, leave):
    """A random choice: its short form, and its long form with `give` for each value."""
    def branch(more=()):
        if rng.random() < 0.15:
            text = leave(number([*names, *more]))
            return f"{{ {text} }}", f"{{ {text} }}"
        value = number([*names, *more])
        return value, f"{{ {give(value)} }}"

    kind = rng.randrange(5)
    if kind < 2:
        short = long = ""
        for i in range(rng.choice([1, 1, 2])):
            a, b = branch()
            head = f"{'else ' if i else ''}if {condition(names)} "
            short += head + (a if a.startswith("{") else f"{{ {a} }}") + " "
            long += head + b + " "
        a, b = branch()
        return short + "else " + (a if a.startswith("{") else f"{{ {a} }}"), long + f"else {b}"
    if kind == 2:
        arms = [("Some(x)", branch(["x"])), ("None", branch())]
        head = "match o"
    elif kind == 3:
        arms = [(str(n), branch()) for n in rng.sample(range(-3, 5), rng.randrange(1, 4))] + [("_", branch())]
        head = f"match {number(names)}"
    else:
        arms = [(f'"{t}"', branch()) for t in rng.sample(["", "a", "b", "é", 'q\\"'], rng.randrange(1, 4))] + [("_", branch())]
        head = "match t"
    return f"{head} {{ {', '.join(f'{p} => {a}' for p, (a, _) in arms)} }}", f"{head} {{ {' '.join(f'{p} => {b}' for p, (_, b) in arms)} }}"


def function(name):
    """The same function twice, as `short` and `long`."""
    names, bodies = ["a", "b"], ["", ""]
    bodies[0] = bodies[1] = "var s: Int = a; "
    names.append("s")
    for i in range(rng.randrange(1, 4)):
        if rng.random() < 0.5:
            v = f"v{i}"
            short, long = choice(names, lambda e: f"set {v} = {e};", lambda e: f"return {e};")
            bodies[0] += f"let {v}: Int = {short}; "
            bodies[1] += f"var {v}: Int = 0; {long} "
            names.append(v)
        else:
            short, long = choice(names, lambda e: f"set s = {e};", lambda e: f"return {e};")
            bodies[0] += f"set s = {short}; "
            bodies[1] += f"{long} "
    short, long = choice(names, lambda e: f"return {e};", lambda e: f"return {e};")
    bodies[0] += f"return {short}; "
    bodies[1] += long
    head = f"(a: Int, b: Int, o: Option<Int>, t: Text) -> Int requires a > -9 && a < 9 && b > -9 && b < 9 && option.or(o, 0) > -9 && option.or(o, 0) < 9 ensures {rng.choice(['result > -40', 'result < 9', 'result != 3', 'result >= a - 30'])} "
    return [f"fn {name}_{k}{head}{{ {body} }}\n" for k, body in zip(("short", "long"), bodies)]


def run(*command, cwd):
    return subprocess.run(command, cwd=cwd, capture_output=True, text=True, timeout=120)


end, count, compiled = time.time() + float(sys.argv[2]), 0, 0
while time.time() < end:
    with tempfile.TemporaryDirectory() as folder:
        pairs = [function(f"f{i}") for i in range(8)]
        calls = "".join(f'set out{k} = out{k} ++ int.to_text(f{i}_{k}(a, b, o, t)) ++ " ";\n' for i in range(8) for k in ("short", "long"))
        main = f"""fn main(console: Console) -> Int {{
    var same: Bool = true;
    for a in int.range(-4, 5) {{ for b in [-2, 0, 3] {{ for o in [None, Some(1), Some(-3)] {{ for t in ["", "a", "é", "q\\"", "z"] {{
        var outshort: Text = ""; var outlong: Text = "";
        {calls}
        if outshort != outlong {{ set same = false; console.print(console, "DIFFERENT " ++ outshort ++ "/ " ++ outlong); }}
        console.print(console, outshort);
    }} }} }} }}
    if same {{ return 0; }}
    return 1;
}}
"""
        # contracts would only stop the comparison, so they are for the prover
        plain = re.sub(r" ensures [^{]*(?=\{)", " ", "".join(s + l for s, l in pairs))
        open(f"{folder}/run.fact", "w").write(plain + main)
        open(f"{folder}/prove.fact", "w").write("".join(s + l for s, l in pairs))
        run(factory, "fmt", "run.fact", "--write", cwd=folder)
        again = run(factory, "fmt", "run.fact", "--check", cwd=folder)
        first = run(factory, "run", "run.fact", cwd=folder)
        if first.returncode or again.returncode:
            sys.exit(f"FAIL {first.returncode} {again.stderr}\n{first.stdout[-600:]}{first.stderr[-1500:]}\n{plain}")
        proofs = run(factory, "prove", "prove.fact", cwd=folder).stdout
        verdicts = {name: verdict for verdict, name in re.findall(r"^(proved|unknown) +(f\d+_\w+)", proofs, re.M)}
        for i in range(8):
            if verdicts.get(f"f{i}_short") != verdicts.get(f"f{i}_long") or f"f{i}_short" not in verdicts:
                sys.exit(f"FAIL proofs differ: {verdicts}\n{pairs[i][0]}{pairs[i][1]}")
        if count % 40 == 0:
            run(factory, "build", "run.fact", "--output", "native", cwd=folder)
            if run("./native", cwd=folder).stdout != first.stdout:
                sys.exit(f"FAIL native differs\n{plain}")
            compiled += 8
        count += 8
print(f"values fuzz: {count} functions both ways, {compiled} compiled, no differences")
