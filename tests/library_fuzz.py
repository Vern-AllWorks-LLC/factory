#!/usr/bin/env python3
"""Compares patterns and dates with those of Python. Usage: tests/library_fuzz.py FACTORY SECONDS [SEED]

Patterns that repeat something empty are left out, because engines without
backtracking treat them differently from Python, and so is what comes after an
empty match, where languages disagree.
Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License."""
import datetime, json, os, random, re, subprocess, sys, tempfile, time

rng = random.Random(int(sys.argv[3]) if len(sys.argv) > 3 else 1)
SOURCE = """fn all(p: Text, t: Text) -> List<List<Text>> { return regex.find_all(p, t); }
fn first(p: Text, t: Text) -> Option<List<Text>> { return regex.find(p, t); }
fn swap(p: Text, t: Text, w: Text) -> Text { return regex.replace(p, t, w); }
fn show(ms: Int) -> List<Text> { return [date.format(ms), int.to_text(date.weekday(ms)), json.encode(date.parts(ms)), json.encode(date.from_parts(date.parts(ms)))]; }
fn read(t: Text) -> Option<Int> { return date.parse(t); }
"""
ATOMS = ["a", "b", "c", "é", ".", "[ab]", "[^a]", "[a-c]", "\\d", "\\w", "\\W", "\\s", "1", "\\.", "[\\d.]", "^", "$", "\\b", "\\B", "-", " ", "[^\\w]"]


def empty(pattern):
    """Whether it can match nothing, wherever it stands."""
    for mark in ("\\b", "\\B", "$"):
        pattern = pattern.replace(mark, "(?:)")
    return re.fullmatch(re.sub(r"(?<!\[)\^", "(?:)", pattern), "") is not None


def atom(depth):
    if depth and rng.random() < 0.25:
        return rng.choice(["(", "(?:"]) + alternatives(depth - 1) + ")"
    return rng.choice(ATOMS)


def repeated(depth):
    a = atom(depth)
    return a if empty(a) else a + rng.choice(["", "", "", "*", "+", "?", "*?", "+?", "??", "{2}", "{1,2}", "{0,3}?", "{2,}"])


def alternatives(depth):
    return "|".join("".join(repeated(depth) for _ in range(rng.randrange(1, 4))) for _ in range(rng.choice([1, 1, 1, 2, 3])))


def matches(compiled, text):
    out, at = [], 0
    while at <= len(text) and (m := compiled.search(text, at)):
        out.append(["" if g is None else g for g in (m[0], *m.groups())])
        at = m.end() + (m.end() == m.start())
    return out


with tempfile.TemporaryDirectory() as folder:
    path = os.path.join(folder, "f.fact")
    open(path, "w").write(SOURCE)
    server = subprocess.Popen([os.path.abspath(sys.argv[1]), "serve", path], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, encoding="utf-8")
    server.stdout.readline()

    def call(name, **arguments):
        server.stdin.write(f"call\t{name}\t{json.dumps(arguments)}\t\n")
        server.stdin.flush()
        fields = server.stdout.readline().rstrip("\n").split("\t")
        if fields[0] != "result":
            sys.exit(f"FAIL {name} {arguments}: {fields}")
        return json.loads(fields[1])

    end, patterns, dates = time.time() + float(sys.argv[2]), 0, 0
    while time.time() < end:
        pattern = rng.choice(["", "", "", "(?i)"]) + alternatives(2)
        text = "".join(rng.choice("abcABé1. -\n") for _ in range(rng.randrange(1, 14)))
        compiled = re.compile(pattern.replace("$", "\\Z"), re.ASCII)
        if compiled.groups <= 15:
            want = matches(compiled, text)
            got = call("all", p=pattern, t=text)
            if got != want or call("first", p=pattern, t=text) != (want[0] if want else None):
                sys.exit(f"FAIL {pattern!r} on {text!r}: {got}, wanted {want}")
            patterns += 1
        ms = rng.randrange(-62135596800000, 253402300800000) if rng.random() < 0.7 else rng.randrange(-10**12, 4 * 10**12) // 86400000 * 86400000 + rng.choice([-1, 0, 1])
        d = datetime.datetime(1970, 1, 1, tzinfo=datetime.timezone.utc) + datetime.timedelta(milliseconds=ms)
        shown = f"{d.year:04}-{d.month:02}-{d.day:02}T{d:%H:%M:%S}" + (f".{d.microsecond // 1000:03}" if d.microsecond else "") + "Z"
        parts = dict(year=d.year, month=d.month, day=d.day, hour=d.hour, minute=d.minute, second=d.second, millisecond=d.microsecond // 1000)
        got = call("show", ms=ms)
        if [got[0], int(got[1]), json.loads(got[2]), json.loads(got[3])] != [shown, d.isoweekday(), parts, ms] or call("read", t=shown) != ms:
            sys.exit(f"FAIL date {ms}: {got}, wanted {shown} {d.isoweekday()}")
        y, m, day = rng.randrange(1, 10000), rng.randrange(0, 14), rng.randrange(0, 33)
        try:
            want = round((datetime.datetime(y, m, day) - datetime.datetime(1970, 1, 1)).total_seconds() * 1000)
        except ValueError:
            want = None
        if call("read", t=f"{y:04}-{m:02}-{day:02}") != want:
            sys.exit(f"FAIL date {y}-{m}-{day}")
        dates += 2
    server.stdin.close()
    if server.wait(timeout=20):
        sys.exit("FAIL: the server did not end well")
print(f"library fuzz: {patterns} patterns, {dates} dates, no differences")
