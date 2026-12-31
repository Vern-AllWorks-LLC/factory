#!/usr/bin/env python3
"""Compares the samples with the same programs in other languages.

Usage: benchmarks/bench.py FACTORY [--runs N] [--only LANGUAGE,...] [--check]

1. Builds every program in a temporary folder. The addresses of web services are
   replaced by a local server with made-up data; nothing else is changed.
2. Checks that every program gives the output and exit status of the Factory
   sample, also for wrong input. With --check, it stops here.
3. Measures, one program at a time and in changing order, and writes results.json.

Needs Linux, gcc, strace, and for each language its tools: g++ with libcurl and
nlohmann-json, cargo, go, a JDK 21 with Gson ($GSON is its jar), Node.js 22.18
or later, Python 3.10 or later. Languages without their tools are left out.
Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License."""
import argparse, json, os, platform, random, re, shutil, statistics, subprocess, sys, tempfile, time
from pathlib import Path

import data

HERE = Path(__file__).resolve().parent
SAMPLES = ["bottles", "guess", "passwords", "todo", "page", "words", "weather", "headlines", "links"]
GRANTS = {
    "bottles": [], "guess": ["--allow-random"], "passwords": ["--allow-random"], "todo": ["--allow-read=.", "--allow-write=."],
    "page": ["--allow-read=.", "--allow-write=."], "words": ["--allow-read=."], "weather": ["NET"], "headlines": ["NET"], "links": ["NET", "--allow-clock"],
}

parser = argparse.ArgumentParser()
parser.add_argument("factory")
parser.add_argument("--runs", type=int, default=10)
parser.add_argument("--only")
parser.add_argument("--check", action="store_true")
options = parser.parse_args()
FACTORY = str(Path(options.factory).resolve())
root = Path(tempfile.mkdtemp(prefix="factory-bench-"))
work = root / "data"
work.mkdir()
web = data.serve()
build_seconds, sizes, commands = {}, {}, {}


def sh(*command, cwd=root, env=None):
    done = subprocess.run([str(c) for c in command], cwd=cwd, capture_output=True, text=True, env=dict(os.environ, **(env or {})))
    if done.returncode:
        sys.exit(f"{' '.join(map(str, command))}\n{done.stdout[-3000:]}{done.stderr[-3000:]}")
    return done.stdout


def copy(source, target):
    """Copy the sources, with the local server in place of the real ones."""
    shutil.copytree(source, target, ignore=shutil.ignore_patterns("target", "node_modules", "__pycache__"))
    for f in target.rglob("*"):
        if f.suffix in (".fact", ".py", ".ts", ".cpp", ".rs", ".go", ".java"):
            text = f.read_text("utf-8")
            for host in data.HOSTS:
                text = text.replace(host, f"{web}/{host.split('/')[2]}")
            f.write_text(text, "utf-8")
    return target


def grants(sample):
    return [f"--allow-net={web.split('/')[2]}" if g == "NET" else g for g in GRANTS[sample]]


def size_of(paths):
    return sum(p.stat().st_size for p in paths)


def build_factory():
    src = copy(HERE.parent / "samples", root / "factory")
    return {s: [FACTORY, "run", src / s / "main.fact", *grants(s), "--"] for s in SAMPLES}, None


def build_native():
    src = root / "factory" if (root / "factory").exists() else copy(HERE.parent / "samples", root / "factory")
    out = root / "native"
    out.mkdir()
    for s in SAMPLES:
        sh(FACTORY, "build", src / s / "main.fact", "--output", out / s, *grants(s), cwd=work)
        sh("strip", out / s)
    return {s: [out / s] for s in SAMPLES}, {s: size_of([out / s]) for s in SAMPLES}


def build_cpp():
    src, out = copy(HERE / "cpp", root / "cpp"), root / "cpp-out"
    out.mkdir()
    for s in SAMPLES:
        sh("g++", "-std=c++20", "-O2", "-s", "-o", out / s, src / f"{s}.cpp", *(["-lcurl"] if "NET" in GRANTS[s] else []))
    return {s: [out / s] for s in SAMPLES}, {s: size_of([out / s]) for s in SAMPLES}


def build_rust():
    src = copy(HERE / "rust", root / "rust")
    sh("cargo", "fetch", "--locked", cwd=src)
    start = time.monotonic()
    sh("cargo", "build", "--release", "--offline", "--config", "profile.release.strip=true", cwd=src, env={"CARGO_TARGET_DIR": str(root / "rust-out")})
    build_seconds["rust"] = time.monotonic() - start  # without the download
    out = root / "rust-out" / "release"
    return {s: [out / s] for s in SAMPLES}, {s: size_of([out / s]) for s in SAMPLES}


def build_go():
    src, out = copy(HERE / "go", root / "go"), root / "go-out"
    out.mkdir()
    sh("go", "build", "-ldflags=-s -w", "-o", f"{out}/", "./...", cwd=src, env={"GOCACHE": str(root / "go-cache"), "GOFLAGS": "-mod=mod"})
    return {s: [out / s] for s in SAMPLES}, {s: size_of([out / s]) for s in SAMPLES}


def build_java():
    src, out, gson = copy(HERE / "java", root / "java"), root / "java-out", os.environ["GSON"]
    sh("javac", "-cp", gson, "-d", out, *src.glob("*.java"))
    return {s: ["java", "-cp", f"{out}:{gson}", s.capitalize()] for s in SAMPLES}, None


def build_typescript():
    src = copy(HERE / "typescript", root / "typescript")
    return {s: ["node", src / f"{s}.ts"] for s in SAMPLES}, None


def build_python():
    src = copy(HERE / "python", root / "python")
    sh(sys.executable, "-m", "compileall", "-q", src)
    return {s: [sys.executable, src / f"{s}.py"] for s in SAMPLES}, None


LANGUAGES = {
    "factory": (build_factory, []), "factory-native": (build_native, ["cc"]), "cpp": (build_cpp, ["g++"]), "rust": (build_rust, ["cargo"]), "go": (build_go, ["go"]),
    "java": (build_java, ["javac"]), "typescript": (build_typescript, ["node"]), "python": (build_python, []),
}

# ---- what is run ----

PLAIN = [
    ("bottles", ["3"]), ("bottles", ["1"]), ("bottles", ["0"]), ("bottles", []), ("bottles", ["1000"]), ("bottles", ["x"]),
    ("passwords", ["11"]), ("passwords", ["129"]), ("todo", ["list"]), ("todo", ["add", " water", 'the "plants" ']), ("todo", ["add", "Zoë <3 \\ 🙂"]), ("todo", ["done", "2"]), ("todo", ["done", "99"]),
    ("todo", ["done", "x"]), ("todo", ["add", " "]), ("todo", ["fly"]), ("todo-none", ["list"]), ("todo-none", ["add", "first"]), ("page", ["small.txt", "out.html"]), ("page", ["none.txt", "out.html"]), ("page", ["bad.txt", "out.html"]), ("page", ["small.txt"]),
    ("words", ["small.txt", "w0.txt"]), ("words", ["none.txt", "small.txt"]), ("words", ["bad.txt"]), ("words", []),
    ("weather", ["00007"]), ("weather", ["Exampleton,", "maine"]), ("weather", ["Exampleton, Exampleton"]), ("weather", ["Exampleton, Utah"]), ("weather", ["Nowhere"]), ("weather", []),
    ("headlines", ["3"]), ("headlines", []), ("headlines", ["0"]), ("links", [f"{web}/links"]),
]
SMALL = "# Hi & bye\r\n\r\nfirst <b>line</b>\n- one 'a'\n-  two\n-\nlast \"line\"\n#no heading\n- end"
MEASURED = {
    "bottles": ["99"], "guess": [], "passwords": ["20"], "todo": ["add", "one", "more"], "page": ["notes.txt", "out.html"], "words": [f"w{i}.txt" for i in range(4)],
    "weather": ["00007"], "headlines": ["5"], "links": [f"{web}/links"],
}


def prepare(count=6):
    for f in work.iterdir():
        f.unlink()
    (work / "small.txt").write_bytes(SMALL.encode())
    (work / "bad.txt").write_bytes(b"caf\xe9 latin\n")
    (work / "todo.json").write_text(data.tasks(count), "utf-8")
    (work / "notes.txt").write_text(data.notes(5000), "utf-8")
    (work / "input").write_text("".join(f"{n}\n" for n in (101, 102, 103, 104, 105, 106, 107, 108, 109, 110)))
    for i in range(4):
        (work / f"w{i}.txt").write_text(data.words(2000, i), "utf-8")


def run(command, args, text=""):
    done = subprocess.run([str(c) for c in command] + args, cwd=work, input=text, capture_output=True, text=True, errors="replace", timeout=60)
    files = {f: (work / f).read_text("utf-8") for f in ("todo.json", "out.html") if (work / f).exists()}
    return done.returncode, done.stdout, files, bool(done.stderr)


def check():
    """Every program must do what the Factory sample does."""
    wrong = checks = 0
    for language, programs in commands.items():
        for sample, args in PLAIN:
            sample, _, none = sample.partition("-")  # todo-none: without a file to start from
            prepare()
            if none:
                (work / "todo.json").unlink()
            want = run(commands["factory"][sample], args)
            prepare()
            if none:
                (work / "todo.json").unlink()
            got = run(programs[sample], args)
            checks += 1
            if got != want:
                wrong += 1
                print(f"DIFFERENT {language} {sample} {args}\n  got    {got}\n  wanted {want}"[:1500])
        code, out, _, _ = run(programs["passwords"], [])
        good = code == 0 and re.fullmatch("[a-zA-Z2-9]{20}\n", out) and not re.search("[lIO]", out)
        code, out, _, _ = run(programs["guess"], [], "x\n" + "101\n" * 10)
        good = good and code == 1 and re.fullmatch(r"I am thinking of a number from 1 to 100\.\nThat is not a number\.\n(Too high\.\n){10}It was \d+\.\n", out)
        answers = ""
        while good and not answers.endswith("!\n"):  # until a game is won, which takes some luck
            code, answers, _, _ = run(programs["guess"], [], "\n".join(map(str, range(1, 11))) + "\n")
            good = re.fullmatch(r"I am thinking of a number from 1 to 100\.\n(Too low\.\n){0,10}(Right, after \d+!|It was \d+\.)\n", answers)
        checks += 2
        if not good:
            wrong += 1
            print(f"DIFFERENT {language} passwords or guess")
    print(f"{checks} checks in {len(commands)} variants, {wrong} differences")
    return not wrong


def lines(language, sample):
    """Lines of code without blank lines, comments and tests."""
    if language.startswith("factory"):
        text = "\n".join(f.read_text("utf-8") for f in sorted((HERE.parent / "samples" / sample).glob("*.fact")))
        text = re.sub(r'(?ms)^test "[^\n]*\{\n.*?^\}\n', "", text)
        text = re.sub(r'(?m)^const towns: .*\n', "", text)  # only used by a test
    else:
        name = {"cpp": f"cpp/{sample}.cpp", "rust": f"rust/src/bin/{sample}.rs", "go": f"go/{sample}/main.go", "java": f"java/{sample.capitalize()}.java"}.get(language)
        name = name or f"{language}/{sample}.{'ts' if language == 'typescript' else 'py'}"
        text = (HERE / name).read_text("utf-8")
        if "NET" in GRANTS[sample] and language == "cpp":
            text += (HERE / "cpp/http.hpp").read_text("utf-8")
        if sample in ("page", "words") and language == "cpp":
            text += (HERE / "cpp/utf8.hpp").read_text("utf-8")
        if sample in ("headlines", "links") and language == "java":
            text += (HERE / "java/Html.java").read_text("utf-8")
    return sum(1 for l in text.splitlines() if l.strip() and not l.strip().startswith(("//", "#include", "# ")))


def trace(command, args):
    """Processes, threads and system calls of one run."""
    log = root / "trace"
    with open(work / "input") as stdin:
        subprocess.run(["strace", "-f", "-qq", "-o", str(log), *map(str, command), *args], cwd=work, stdin=stdin, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=120)
    text = log.read_text(errors="replace").splitlines()
    calls = [l for l in text if re.match(r"\d+ +\w+\(", l)]
    made = [l for l in calls if re.match(r"\d+ +(clone3?|v?fork)\(", l)]
    threads = sum("CLONE_THREAD" in l for l in made)
    return {"processes": 1 + len(made) - threads, "threads": 1 + threads, "system_calls": len(calls)}


def measure():
    sh("gcc", "-O2", "-o", root / "measure", HERE / "measure.c")
    results = {}
    for language, programs in commands.items():
        for sample in SAMPLES:
            prepare(1000)
            results[language, sample] = {"language": language, "sample": sample, "runs": [], **trace(programs[sample], MEASURED[sample]), "lines": lines(language, sample)}
            if sizes.get(language):
                results[language, sample]["program_bytes"] = sizes[language][sample]
    order = [(l, s) for l in commands for s in SAMPLES]
    for n in range(options.runs + 1):  # the first round only warms up
        random.Random(n).shuffle(order)
        for language, sample in order:
            if sample == "todo":
                (work / "todo.json").write_text(data.tasks(1000), "utf-8")
            out = sh(root / "measure", work / "input", *commands[language][sample], *MEASURED[sample], cwd=work).split()
            want = 1 if sample in ("guess", "links") else 0
            if int(out[3]) != want:
                sys.exit(f"{language} {sample} ended with status {out[3]}")
            if n:
                results[language, sample]["runs"].append([float(out[0]), float(out[1]), int(out[2])])
    for r in results.values():
        wall, cpu, memory = zip(*r.pop("runs"))
        quarter = statistics.quantiles(wall, n=4)
        r.update(ms=round(statistics.median(wall) * 1e3, 2), ms_low=round(quarter[0] * 1e3, 2), ms_high=round(quarter[2] * 1e3, 2),
                 cpu_ms=round(statistics.median(cpu) * 1e3, 2), memory_mb=round(statistics.median(memory) / 1024, 1))
    return list(results.values())


def version(*command):
    return subprocess.run(command, capture_output=True, text=True).stdout.splitlines()[0]


try:
    wanted = options.only.split(",") if options.only else list(LANGUAGES)
    for language in ["factory", *[w for w in wanted if w != "factory"]]:
        build, tools = LANGUAGES[language]
        if language == "typescript" and shutil.which("node") and tuple(map(int, version("node", "--version")[1:].split(".")[:2])) < (22, 18):
            tools = ["node 22.18"]
        missing = [t for t in tools if not shutil.which(t)] + (["Gson"] if language == "java" and not os.environ.get("GSON") else [])
        if missing:
            print(f"SKIPPED {language}: no {missing[0]}")
            continue
        start = time.monotonic()
        commands[language], sizes[language] = build()
        build_seconds.setdefault(language, time.monotonic() - start)
        print(f"built {language} in {build_seconds[language]:.1f} s", flush=True)
    if not check():
        sys.exit(1)
    if not options.check:
        results = measure()
        cpu = next((l.split(":")[1].strip() for l in open("/proc/cpuinfo") if l.startswith("model name")), "?")
        tools = {"factory": version(FACTORY, "help").split(" - ")[0], "cpp": version("g++", "--version"), "rust": version("rustc", "--version"), "go": version("go", "version"),
                 "java": version("java", "--version"), "typescript": f"Node.js {version('node', '--version')}", "python": platform.python_version()}
        about = {"runs": options.runs, "machine": f"{cpu}, {os.cpu_count()} processors, Linux {platform.release()}", "tools": tools, "delay_ms": data.DELAY * 1e3, "word_bytes": sum((work / f"w{i}.txt").stat().st_size for i in range(4)),
                 "build_seconds": {k: round(v, 1) for k, v in build_seconds.items()}}
        (HERE / "results.json").write_text(json.dumps({"about": about, "results": results}, indent=1) + "\n")
        print("wrote results.json")
finally:
    shutil.rmtree(root)
