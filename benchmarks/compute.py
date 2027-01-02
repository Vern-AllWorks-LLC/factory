#!/usr/bin/env python3
"""Compares small computations in Factory and other languages.

Usage: benchmarks/compute.py FACTORY [--runs N] [--check]

Builds the programs in compute/, checks that all give the same answers, and
measures them one at a time and in changing order. Writes compute.json, from
which chart.py fills in the tables. With --check it stops before measuring and
uses small sizes. Needs Linux, gcc and the tools of each language, as bench.py
does. Languages without their tools are left out.
Copyright (c) 2027 Vern AllWorks LLC (vernallworks.com). MIT License."""
import argparse, json, os, platform, random, shutil, statistics, subprocess, sys, tempfile
from pathlib import Path

SOURCES = Path(__file__).resolve().parent / "compute"
# for each computation, its size when it is measured and when it is only checked
SIZES = {"calls": (32, 15), "loop": (200_000, 2000), "primes": (2_000_000, 5000), "distance": (2000, 60), "products": (1_000_000, 1000), "map": (500_000, 5000), "keys": (100_000, 2500), "sort": (500_000, 3000)}

parser = argparse.ArgumentParser()
parser.add_argument("factory")
parser.add_argument("--runs", type=int, default=10)
parser.add_argument("--check", action="store_true")
options = parser.parse_args()
FACTORY = str(Path(options.factory).resolve())
LIMIT = "--max-steps=100000000000"


def sh(*command, **more):
    done = subprocess.run([str(c) for c in command], capture_output=True, text=True, **more)
    if done.returncode:
        sys.exit(f"{' '.join(map(str, command))}\n{done.stdout[-3000:]}{done.stderr[-3000:]}")
    return done.stdout


def build(out):
    """The command for each language, without the computation and its size."""
    programs = {"factory": [FACTORY, "run", SOURCES / "compute.fact", LIMIT, "--"]}
    for language, tool, command, program in (
            ("factory-native", "cc", [FACTORY, "build", SOURCES / "compute.fact", "--output", out / "native", LIMIT], [out / "native"]),
            ("cpp", "g++", ["g++", "-std=c++20", "-O2", "-o", out / "cpp", SOURCES / "compute.cpp"], [out / "cpp"]),
            ("rust", "rustc", ["rustc", "--edition=2021", "-C", "opt-level=3", "-o", out / "rust", SOURCES / "compute.rs"], [out / "rust"]),
            ("go", "go", ["go", "build", "-o", out / "go", SOURCES / "compute.go"], [out / "go"]),
            ("java", "javac", ["javac", "-d", out, SOURCES / "Compute.java"], ["java", "-cp", out, "Compute"]),
            ("typescript", "node", None, ["node", SOURCES / "compute.ts"]),
            ("python", sys.executable, None, [sys.executable, SOURCES / "compute.py"])):
        if not shutil.which(tool):
            print(f"SKIPPED {language}: no {tool}")
            continue
        if command:
            sh(*command, env={**os.environ, "GOCACHE": str(out / "go-cache"), "GO111MODULE": "off"})
        programs[language] = program
    return programs


with tempfile.TemporaryDirectory(prefix="factory-compute-") as folder:
    out = Path(folder)
    programs = build(out)
    for name, sizes in SIZES.items():
        answers = {language: sh(*program, name, sizes[options.check]).strip() for language, program in programs.items()}
        if len(set(answers.values())) != 1:
            sys.exit(f"DIFFERENT {name}: {answers}")
    print(f"{len(SIZES)} computations, {len(programs)} variants, same answers")
    if not options.check:
        sh("gcc", "-O2", "-o", out / "measure", SOURCES.parent / "measure.c")
        runs = {(language, name): [] for language in programs for name in SIZES}
        for n in range(options.runs + 1):  # the first round only warms up
            order = list(runs)
            random.Random(n).shuffle(order)
            for language, name in order:
                seconds, _, memory, status = sh(out / "measure", "/dev/null", *programs[language], name, SIZES[name][0]).split()
                if status != "0":
                    sys.exit(f"{language} {name} ended with status {status}")
                if n:
                    runs[language, name].append((float(seconds) * 1e3, int(memory) / 1024))
        results = [{"language": language, "computation": name, "ms": round(statistics.median(t for t, _ in r), 2), "ms_least": round(min(t for t, _ in r), 2), "memory_mb": round(statistics.median(m for _, m in r), 1)}
                   for (language, name), r in runs.items()]
        about = {"factory": sh(FACTORY, "help").split(" - ")[0], "runs": options.runs, "machine": platform.machine(), "sizes": {name: sizes[0] for name, sizes in SIZES.items()}}
        (SOURCES.parent / "compute.json").write_text(json.dumps({"about": about, "results": results}, indent=1) + "\n")
        print("wrote compute.json")
