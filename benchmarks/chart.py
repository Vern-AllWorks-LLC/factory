#!/usr/bin/env python3
"""Draws the charts and fills the tables of docs/BENCHMARKS.md from results.json, compute.json and versions.json.
Usage: benchmarks/chart.py
Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License."""
import json, re, statistics
from html import escape
from pathlib import Path

HERE = Path(__file__).resolve().parent
DOCS = HERE.parent / "docs"
report = json.loads((HERE / "results.json").read_text("utf-8"))
RESULTS = {(r["language"], r["sample"]): r for r in report["results"]}
NAMES = {"factory": "Factory, run", "factory-native": "Factory, native", "cpp": "C++", "rust": "Rust", "go": "Go", "java": "Java", "typescript": "TypeScript", "python": "Python"}
SAMPLES = {
    "bottles": "99 bottles", "guess": "Guess the number", "passwords": "Password generator", "todo": "To-do list, 1,000 tasks", "page": "Notes to a page, 5,000 lines",
    "words": "Word count, 4 files", "weather": "Weather, 2 requests in turn", "headlines": "Headlines, 3 requests at once", "links": "Link checker, 40 requests, 8 at once",
}
LANGUAGES = [l for l in NAMES if (l, "bottles") in RESULTS]
SURFACE, INK, QUIET, AXIS, FACTORY, OTHER = "#ffffff", "#191919", "#666666", "#d9d9d9", "#257de0", "#a8a8a8"
ROW, BAR, LABEL, WIDTH = 20, 12, 104, 320


def number(value):
    return f"{value:,.0f}" if value >= 100 else f"{value:.0f}" if value >= 20 or value == int(value) else f"{value:.1f}"


def panel(x, y, title, values):
    """One small bar chart with its own scale, from zero."""
    out = [f'<text x="{x}" y="{y + 12}" font-size="13" font-weight="600" fill="{INK}">{escape(title)}</text>']
    top, room = y + 24, WIDTH - LABEL - 64
    most = max(v for _, v in values)
    both = {"factory", "factory-native"} <= {l for l, _ in values}
    for i, (language, value) in enumerate(values):
        mid, length = top + i * ROW + ROW / 2, max(value / most * room, 1)
        left, r = x + LABEL, min(4, length / 2)
        color = FACTORY if language.startswith("factory") else OTHER
        out.append(f'<text x="{left - 8}" y="{mid + 4}" font-size="12" text-anchor="end" fill="{INK if color == FACTORY else QUIET}">{NAMES[language] if both or language == "factory-native" else NAMES[language].split(",")[0]}</text>')
        out.append(f'<path d="M{left} {mid - BAR / 2}h{length - r:.1f}q{r:.1f} 0 {r:.1f} {r:.1f}v{BAR - 2 * r:.1f}q0 {r:.1f} {-r:.1f} {r:.1f}h{r - length:.1f}z" fill="{color}"/>')
        out.append(f'<text x="{left + length + 6:.1f}" y="{mid + 4}" font-size="12" fill="{INK}">{number(value)}</text>')
    out.append(f'<path d="M{x + LABEL} {top}v{len(values) * ROW}" stroke="{AXIS}"/>')
    return "\n".join(out)


def draw(name, title, subtitle, panels, columns):
    height = 24 + 20 + len(LANGUAGES) * ROW + 24
    rows = -(-len(panels) // columns)
    total_width, total_height = 24 + columns * (WIDTH + 24), 72 + rows * height
    body = "\n".join(panel(24 + (i % columns) * (WIDTH + 24), 76 + i // columns * height, t, v) for i, (t, v) in enumerate(panels))
    text = " ".join(f"{t}: " + ", ".join(f"{NAMES[l]} {number(n)}" for l, n in v) + "." for t, v in panels)
    (DOCS / "images").mkdir(exist_ok=True)
    (DOCS / "images" / name).write_text(
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {total_width} {total_height}" width="{total_width}" height="{total_height}" '
        f'font-family="system-ui, -apple-system, Segoe UI, Helvetica, Arial, sans-serif" role="img" aria-labelledby="t d">\n'
        f'<title id="t">{escape(title)}</title><desc id="d">{escape(text)}</desc>\n<rect width="100%" height="100%" fill="{SURFACE}"/>\n'
        f'<text x="24" y="32" font-size="18" font-weight="600" fill="{INK}">{escape(title)}</text>\n'
        f'<text x="24" y="52" font-size="13" fill="{QUIET}">{escape(subtitle)}</text>\n{body}\n</svg>\n', "utf-8")


def each(key, sample):
    return [(l, RESULTS[l, sample][key]) for l in LANGUAGES if key in RESULTS[l, sample]]


def over_all(key, how, scale=1.0):
    return [(l, how([RESULTS[l, s][key] for s in SAMPLES]) * scale) for l in LANGUAGES if key in RESULTS[l, "bottles"]]


def source(language, sample):
    """The files of one program: its code, and the tests in it."""
    if language == "factory":
        text = "".join(f.read_text("utf-8") for f in sorted((HERE.parent / "samples" / sample).glob("*.fact")))
        tests = "".join(re.findall(r'(?ms)^(?:const towns: [^\n]*\n|test "[^\n]*\{\n.*?^\}\n)', text))
        return len(text) - len(tests), len(tests)
    names = {"cpp": f"{sample}.cpp", "rust": f"src/bin/{sample}.rs", "go": f"{sample}/main.go", "java": f"{sample.capitalize()}.java", "typescript": f"{sample}.ts", "python": f"{sample}.py"}
    return len((HERE / language / names[language]).read_text("utf-8")), 0


# The log of the session has the tokens and seconds of each batch of files. From
# the length that the files had then follows what a character took, and from that
# what the programs as they are now would take.
writing = json.loads((HERE / "writing.json").read_text("utf-8"))
SHARED = {"cpp": ["http.hpp"], "java": ["Html.java"]}
WRITTEN = {}
for batch in writing["batches"]:
    pieces = {(l, s): source(l, s) for l in batch["languages"] for s in SAMPLES}
    shared = {l: sum(len((HERE / l / f).read_text("utf-8")) for f in SHARED.get(l, [])) for l in batch["languages"]}
    length = batch["characters"]
    for language in batch["languages"]:
        code = sum(c for (l, _), (c, _) in pieces.items() if l == language) + shared[language]
        WRITTEN[language] = {"tokens": code / length * batch["output_tokens"], "seconds": code / length * batch["seconds"], "samples": {s: pieces[language, s][0] / length * batch["output_tokens"] for s in SAMPLES}}
        WRITTEN[language]["tests"] = sum(t for (l, _), (_, t) in pieces.items() if l == language) / length * batch["output_tokens"]
WRITERS = [l for l in NAMES if l in WRITTEN]


def rounded(value):
    return f"{round(value, -1):,.0f}" if value < 1000 else f"{round(value, -2):,.0f}"


draw("run-time.svg", "Run time of each sample", "Milliseconds from start to end, median. Less is better. Every panel has its own scale.", [(t, each("ms", s)) for s, t in SAMPLES.items()], 3)
draw("resources.svg", "What the programs use, and what it takes to write them", "Less is better, except that threads are neither good nor bad. Every panel has its own scale.", [
    ("Peak memory in MB, median of the nine", over_all("memory_mb", statistics.median)),
    ("CPU time in ms, median of the nine", over_all("cpu_ms", statistics.median)),
    ("Compiled program in KB, median of the nine", over_all("program_bytes", statistics.median, 1 / 1024)),
    ("Threads started by the link checker", each("threads", "links")),
    ("Lines of code, all nine together", [(l, n) for l, n in over_all("lines", sum) if l != "factory-native"]),
    ("Tokens to write all nine, about", [(l, round(WRITTEN[l]["tokens"], -2)) for l in WRITERS]),
], 3)


def table(key, show=number, scale=1.0):
    head = "| | " + " | ".join(t.split(",")[0] for t in SAMPLES.values()) + " |\n|" + " --- |" + " ---: |" * len(SAMPLES) + "\n"
    rows = (f"| {NAMES[l]} | " + " | ".join(show(RESULTS[l, s][key] * scale) for s in SAMPLES) + " |" for l in LANGUAGES if key in RESULTS[l, "bottles"])
    return head + "\n".join(rows)


about = report["about"]
seconds = about["build_seconds"]
TABLES = {
    "ms": table("ms"), "cpu": table("cpu_ms"), "memory": table("memory_mb"), "processes": table("processes"), "threads": table("threads"), "calls": table("system_calls"),
    "lines": table("lines"), "size": table("program_bytes", scale=1 / 1024),
    "build": "| | " + " | ".join(NAMES[l] for l in LANGUAGES if seconds[l] >= 1) + " |\n|" + " --- |" + " ---: |" * sum(seconds[l] >= 1 for l in LANGUAGES)
             + "\n| Seconds | " + " | ".join(number(seconds[l]) for l in LANGUAGES if seconds[l] >= 1) + " |",
    "writing": "| | Tokens | Seconds | Cost | Programs that needed a repair |\n| --- | ---: | ---: | ---: | --- |\n" + "\n".join(
        f"| {NAMES[l].split(',')[0]} | {rounded(WRITTEN[l]['tokens'])} | {WRITTEN[l]['seconds']:.0f} | ${WRITTEN[l]['tokens'] * writing['dollars_per_million_output_tokens'] / 1e6:.2f} | "
        f"{len(writing['repaired'].get(l, []))} of 9{': ' + ', '.join(writing['repaired'][l]) if l in writing['repaired'] else ''} |" for l in WRITERS),
    "tokens": "| | " + " | ".join(t.split(",")[0] for t in SAMPLES.values()) + " |\n|" + " --- |" + " ---: |" * len(SAMPLES) + "\n" + "\n".join(
        f"| {NAMES[l].split(',')[0]} | " + " | ".join(rounded(WRITTEN[l]["samples"][s]) for s in SAMPLES) + " |" for l in WRITERS),
    "setup": f"- Machine: {about['machine']}, a virtual server.\n- Tools: " + "; ".join(about["tools"].values()) + ".\n"
             f"- Each program ran {about['runs']} times after one run to warm up, in changing order, with nothing else running. The tables show medians.",
}
compute = json.loads((HERE / "compute.json").read_text("utf-8"))
COMPUTED = {(r["language"], r["computation"]): r for r in compute["results"]}
for name, key in (("compute", "ms"), ("compute-memory", "memory_mb")):
    TABLES[name] = "| | " + " | ".join(c.capitalize() for c in compute["about"]["sizes"]) + " |\n|" + " --- |" + " ---: |" * len(compute["about"]["sizes"]) + "\n" + "\n".join(
        f"| {NAMES[l]} | " + " | ".join(number(COMPUTED[l, c][key]) for c in compute["about"]["sizes"]) + " |" for l in dict.fromkeys(l for l, _ in COMPUTED))
versions = json.loads((HERE / "versions.json").read_text("utf-8"))["results"]
MEASURED = {(r["version"], r["task"]): r for r in versions}
TASKS, KNOWN = list(dict.fromkeys(r["task"] for r in versions)), [v for v in dict.fromkeys(r["version"] for r in versions) if v != "rust"]
TITLES = {"words": "Word count", "page": "Notes to a page"}
for name, key in (("versions", "ms"), ("versions-memory", "memory_mb")):
    def cell(version, task):
        value, rust = MEASURED[version, task][key], MEASURED["rust", task][key]
        return number(value) + (f" ({number(value / rust)}x)" if key == "ms" and version != "rust" else "")
    TABLES[name] = "| | " + " | ".join(v.capitalize() for v in [*KNOWN, "rust"]) + " |\n| --- |" + " ---: |" * (len(KNOWN) + 1) + "\n" + "\n".join(
        f"| {TITLES.get(t, t.capitalize())} | " + " | ".join(cell(v, t) for v in [*KNOWN, "rust"]) + " |" for t in TASKS)
print({l: (round(w["tokens"]), round(w["seconds"]), round(w["tests"])) for l, w in WRITTEN.items()})
page = DOCS / "BENCHMARKS.md"
text = page.read_text("utf-8")
for name, content in TABLES.items():
    text, n = re.subn(rf"(<!-- {name} -->\n).*?(<!-- end -->)", lambda m: m[1] + content + "\n" + m[2], text, flags=re.S)
    if n != 1:
        raise SystemExit(f"docs/BENCHMARKS.md needs one place for {name}")
page.write_text(text, "utf-8")
