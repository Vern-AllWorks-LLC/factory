#!/usr/bin/env python3
"""Compares compiled programs with the interpreter. Usage: tests/native_fuzz.py FACTORY SECONDS [SEED]

Random programs change lists and maps, some of which have a second owner, and
call each other. Output, steps, and the place and trace of a fault must be the
same, also when the program runs out of steps or memory at some point.
Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License."""
import json, os, random, subprocess, sys, tempfile, time

LOCALS = """var xs: List<Int> = from; var ys: List<Int> = [5, 6]; var ts: List<Text> = ["a", "c"]; var ns: List<List<Int>> = [[1], from];
    var bs: List<Bool> = [true, false]; var fs: List<Float> = [0.5, -0.0]; var ms: List<Mood> = [Mood.Calm];
    var m: Map<Int, Int> = counts; var w: Map<Text, Int> = map.empty(); var g: Map<Text, List<Int>> = map.empty();"""


def program(rng):
    """A program as text. `k` counts the functions before, which a function may call."""
    def number(depth=2):
        if depth == 0 or rng.random() < 0.3:
            return rng.choice(["i", "n", str(rng.randrange(-2, 9))])
        d = depth - 1
        return rng.choice([
            lambda: f"({number(d)} {rng.choice('+-*')} {number(d)}) % 50", lambda: f"int.max({number(d)}, {number(d)})", lambda: f"int.min({number(d)}, {number(d)})",
            lambda: f"list.length({rng.choice(['xs', 'ys', 'ts', 'ns'])})", lambda: f"map.length({rng.choice('mwg')})",
            lambda: f"option.or(map.get(m, {number(d)}), {number(d)})", lambda: f"option.or(map.get(w, {text(d)}), {number(0)})",
            lambda: f"option.or(list.get({numbers(d)}, {number(d)}), {number(d)})", lambda: f"list.at({rng.choice(['xs', 'ys'])}, {index('xs')})",
            lambda: f"result.or(half({number(d)}), {number(d)})", lambda: f"list.length({numbers(d)})",
            lambda: f"list.length({rng.choice(['bs', 'fs', 'ms'])})", lambda: f"sum(json_trip({numbers(d)}))",
            lambda: f"option.or(float.to_int(float.mul(list.at(fs, {index('fs')}), 4.0)), 0)"])()

    def index(name):
        """Mostly valid."""
        return str(rng.randrange(0, 5)) if rng.random() < 0.15 else f"({number(0)} * {number(0)} % 3 + 3) % int.max(1, list.length({name}))"

    def text(depth=1):
        if depth == 0 or rng.random() < 0.5:
            return rng.choice(['"a"', '"b"', '"é"', '""', "int.to_text(i)"])
        return rng.choice([lambda: f"{text(0)} ++ {text(0)}", lambda: f"list.at(ts, {index('ts')})"])()

    def numbers(depth=1):
        if depth == 0 or rng.random() < 0.4:
            return rng.choice(["xs", "ys", "[1, n]"])
        return rng.choice([lambda: f"option.or(map.get(g, {text(0)}), {numbers(0)})", lambda: f"list.push({numbers(0)}, {number(0)})",
                           lambda: f"list.at(ns, {index('ns')})", lambda: f"list.concat({numbers(0)}, {numbers(0)})",
                           lambda: f"list.sort_int({numbers(0)})", lambda: f"list.reverse({numbers(0)})", lambda: f"list.slice({numbers(0)}, 0, 1)",
                           lambda: "list.slice(xs, list.length(xs) / 2, list.length(xs))", lambda: "map.keys(m)", lambda: f"int.range({number(0)}, {number(0)})",
                           lambda: f"list.set({numbers(0)}, 0, {number(0)})", lambda: "both(xs, ys)"])()

    def condition():
        return rng.choice([lambda: f"{number(1)} {rng.choice(['<', '<=', '==', '!=', '>'])} {number(1)}", lambda: f"map.has(m, {number(1)})", lambda: f"map.has(w, {text()})",
                           lambda: f"{numbers()} == {numbers()}", lambda: f"result.is_ok(half({number(1)}))", lambda: f"{text()} == {text()}",
                           lambda: f"list.contains({numbers()}, {number(1)})", lambda: f"list.at(bs, {index('bs')})", lambda: f"list.contains(bs, {number(1)} > 2)",
                           lambda: "fs == list.reverse(fs)", lambda: "bs == list.reverse(bs)", lambda: "list.contains(fs, 0.0)", lambda: f"list.contains(ns, {numbers()})"])()

    def change():
        name = rng.choice(["xs", "ys"])
        return rng.choice([
            lambda: f"set {name} = list.push({name}, {number()});", lambda: f"set {name} = list.set({name}, {index(name)}, {number()});",
            lambda: f"set {name} = {numbers()};", lambda: f"set ts = list.push(ts, {text()});", lambda: f"set ts = list.set(ts, {index('ts')}, {text()});",
            lambda: f"set bs = list.push(bs, {condition()});", lambda: f"set bs = list.set(bs, {index('bs')}, {condition()});", lambda: "set bs = list.concat(bs, bs);",
            lambda: f"set fs = list.push(fs, int.to_float({number(1)}));", lambda: f"set fs = list.set(fs, {index('fs')}, 1.25);", lambda: "set fs = json_floats(fs);",
            lambda: f"set ms = list.push(ms, {rng.choice(['Mood.Calm', 'Mood.Loud(level: n)'])});", lambda: f"set ms = list.set(ms, {index('ms')}, Mood.Loud(level: i));",
            lambda: f"set ns = list.push(ns, {numbers()});", lambda: f"set ns = list.set(ns, {index('ns')}, {numbers()});",
            lambda: f"set m = map.set(m, {number()}, {number()});", lambda: f"set m = map.set(m, {number(0)}, option.or(map.get(m, {number(0)}), 0) + 1);",
            lambda: f"set w = map.set(w, {text()}, {number()});", lambda: f"set m = map.remove(m, {number(1)});",
            lambda: f"set g = map.set(g, {text()}, list.push(option.or(map.get(g, {text(0)}), []), {number(1)}));", lambda: f"set g = map.set(g, {text()}, {numbers()});"])()

    def block(depth, k):
        out = []
        for _ in range(rng.randrange(1, 5)):
            kind = rng.random()
            if depth and kind < 0.15:
                out.append(f"if {condition()} {{ {block(depth - 1, k)} }} else {{ {block(depth - 1, k)} }}")
            elif kind < 0.25 and k:
                out.append(f"set n = f{rng.randrange(k)}({number(1)}, {numbers()}, {rng.choice(['m', 'map.empty()'])});")
            elif kind < 0.3:
                out.append(f"set n = {number()};")
            else:
                out.append(change())
        return " ".join(out)

    parts = ["enum Mood { Calm, Loud(level: Int) }",
             "fn sum(xs: List<Int>) -> Int { var t: Int = 0; for x in xs { set t = (t + x) % 1000; } return t; }",
             "fn twice(n: Int) -> Int { return n % 1000 * 2; }",
             "fn big(n: Int) -> Bool { return n > 3; }",
             "fn both(xs: List<Int>, ys: List<Int>) -> List<Int> { let a: List<Int> = parallel twice(x) for x in list.slice(xs, 0, int.min(3, list.length(xs)));"
             " let b: List<Bool> = parallel big(y) for y in a; var out: List<Int> = a; for c in b { if c { set out = list.push(out, 1); } } return list.concat(out, ys); }",
             "fn json_trip(xs: List<Int>) -> List<Int> { let r: Result<List<Int>, Text> = json.decode(json.encode(xs)); return result.or(r, []); }",
             "fn json_floats(xs: List<Float>) -> List<Float> { let r: Result<List<Float>, Text> = json.decode(json.encode(xs)); return result.or(r, [9.5]); }",
             "fn half(n: Int) -> Result<Int, Text> { if n % 2 == 0 { return Ok(n / 2); } return Err(\"odd\"); }"]
    for k in range(3):
        contract = rng.choice(["", "", f" requires list.length(from) < {rng.randrange(3, 30)}", f" ensures result < {rng.randrange(20, 90)}"])
        parts.append(f"""fn f{k}(start: Int, from: List<Int>, counts: Map<Int, Int>) -> Int{contract} {{
    var n: Int = start;
    var i: Int = 0;
    {LOCALS}
    while i < {rng.randrange(1, 6)} {{ {block(2, k)} set i = i + 1; }}
    {"for i2 in xs { set n = (n + i2) % 99; }" if rng.random() < 0.5 else ""}
    if {"true" if rng.random() < 0.7 else "false"} && start < 9 {{ set n = n + sum(xs) + sum(ys) + text.length(json.encode(ns)) + text.length(json.encode(bs)) * 3 + text.length(json.encode(fs)) + text.length(json.encode(ms)); }}
    return (n + list.length(xs) + list.length(ys) + map.length(m) + map.length(w) + list.length(ts) + list.length(ns) + map.length(g)) % 97;
}}""")
    calls = " ".join(f'console.print(console, int.to_text(f{k}({rng.randrange(-3, 9)}, [3, 1, 2], map.set(map.empty(), 1, 2))));' for k in range(3))
    return "\n\n".join([*parts, f"fn main(console: Console) -> Int {{ {calls} return 0; }}"]) + "\n"


def main():
    factory, end = os.path.abspath(sys.argv[1]), time.time() + float(sys.argv[2])
    rng = random.Random(int(sys.argv[3]) if len(sys.argv) > 3 else 1)
    count = faults = 0
    with tempfile.TemporaryDirectory() as folder:
        def run(*command):
            done = subprocess.run(command, cwd=folder, capture_output=True, text=True, timeout=120, stdin=subprocess.DEVNULL)
            return done.returncode, done.stdout, done.stderr

        while time.time() < end:
            text = program(rng)
            with open(f"{folder}/p.fact", "w", encoding="utf-8") as out:
                out.write(text)
            if run(factory, "check", "p.fact")[0]:  # a call that must break its contract
                continue
            # The limit is text in the program, where it can be changed without building again.
            most = b"--max-steps=000300000"
            status, _, said = run(factory, "build", "p.fact", "--output", "native", "--json", "--max-memory=8", most.decode())
            if status:
                sys.exit(f"FAIL build {status}\n{said[:3000]}\n{text}")
            with open(f"{folder}/native", "rb") as file:
                code = file.read()
            if code.count(most) != 1:
                sys.exit("FAIL the limit is not in the program")
            steps = 300000
            for attempt in range(25):
                limit = b"--max-steps=%09d" % (rng.randrange(1, steps + 1) if attempt else steps)
                with open(f"{folder}/native", "wb") as file:
                    file.write(code.replace(most, limit))
                interpreted, native = run(factory, "run", "p.fact", "--json", "--max-memory=8", limit.decode()), run("./native")
                if interpreted != native:
                    sys.exit(f"FAIL {limit.decode()}\ninterpreter {interpreted}\nnative      {native}\n{text}")
                if not attempt:
                    steps = json.loads(native[1])["steps"]
                    faults += native[0] == 3
            count += 1
    print(f"native fuzz: {count} programs with 25 limits each, {faults} fail without one, no differences")


if __name__ == "__main__":
    main()
