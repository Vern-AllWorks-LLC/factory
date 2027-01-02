#!/usr/bin/env python3
"""Compares versions of Factory with each other and with Rust.

Usage: benchmarks/versions.py NAME=FACTORY... [--runs N]

NAME=FACTORY is a version and its `factory` program, such as 0.6.0=old/factory.
Builds the programs in compute/ and two samples with `factory build` of each
version, and the same programs in Rust. Checks that the answers are the same,
measures them one at a time and in changing order, and writes versions.json, from
which chart.py fills in the tables. Needs Linux, gcc, cc and rustc.
Copyright (c) 2027 Vern AllWorks LLC (vernallworks.com). MIT License."""
import argparse, json, random, statistics, subprocess, sys, tempfile
from pathlib import Path

import data

HERE = Path(__file__).resolve().parent
SAMPLES = {"words": [f"w{i}.txt" for i in range(4)], "page": ["notes.txt", "out.html"]}
COMPUTE = {"calls": 32, "loop": 200_000, "primes": 2_000_000, "distance": 2000, "products": 1_000_000, "map": 500_000, "keys": 100_000, "sort": 500_000}

parser = argparse.ArgumentParser()
parser.add_argument("versions", nargs="+", metavar="NAME=FACTORY")
parser.add_argument("--runs", type=int, default=10)
options = parser.parse_args()


def sh(*command, cwd=None):
    done = subprocess.run([str(c) for c in command], cwd=cwd, capture_output=True, text=True)
    if done.returncode:
        sys.exit(f"{' '.join(map(str, command))}\n{done.stdout[-2000:]}{done.stderr[-2000:]}")
    return done.stdout


with tempfile.TemporaryDirectory(prefix="factory-versions-") as folder:
    out = Path(folder)
    programs = {}
    for version in options.versions:
        name, _, factory = version.partition("=")
        factory = Path(factory).resolve()
        sh(factory, "build", HERE / "compute/compute.fact", "--output", out / f"{name}-compute", "--max-steps=100000000000")
        for sample in SAMPLES:
            sh(factory, "build", HERE.parent / "samples" / sample / "main.fact", "--output", out / f"{name}-{sample}", "--allow-read=.", *(["--allow-write=."] if sample == "page" else []))
        programs[name] = name
    for program, source in {"compute": "compute/compute.rs", "words": "rust/src/bin/words.rs", "page": "rust/src/bin/page.rs"}.items():
        sh("rustc", "--edition=2021", "-C", "opt-level=3", "-o", out / f"rust-{program}", HERE / source)
    programs["rust"] = "rust"
    sh("gcc", "-O2", "-o", out / "measure", HERE / "measure.c")
    (out / "notes.txt").write_text(data.notes(5000), "utf-8")
    for i, name in enumerate(SAMPLES["words"]):
        (out / name).write_text(data.words(2000, i), "utf-8")

    def command(version, task):
        return [out / f"{version}-compute", task, COMPUTE[task]] if task in COMPUTE else [out / f"{version}-{task}", *SAMPLES[task]]

    tasks = [*COMPUTE, *SAMPLES]
    for task in tasks:
        answers = {v: sh(*command(v, task), cwd=out) + ((out / "out.html").read_text("utf-8") if task == "page" else "") for v in programs}
        if len(set(answers.values())) != 1:
            sys.exit(f"DIFFERENT {task}")
    runs = {(v, t): [] for v in programs for t in tasks}
    for n in range(options.runs + 1):  # the first round only warms up
        order = list(runs)
        random.Random(n).shuffle(order)
        for version, task in order:
            seconds, _, memory, status = sh(out / "measure", "/dev/null", *command(version, task), cwd=out).split()
            if status != "0":
                sys.exit(f"{version} {task} ended with status {status}")
            if n:
                runs[version, task].append((float(seconds) * 1e3, int(memory) / 1024))
    results = [{"version": v, "task": t, "ms": round(statistics.median(s for s, _ in r), 2), "memory_mb": round(statistics.median(m for _, m in r), 1)} for (v, t), r in runs.items()]
    (HERE / "versions.json").write_text(json.dumps({"runs": options.runs, "results": results}, indent=1) + "\n")
    print("wrote versions.json")
