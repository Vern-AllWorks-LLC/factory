#!/usr/bin/env python3
"""Lets language models write Factory. Usage:

    evals/run.py FACTORY --check                        try the tasks with the solutions that are here
    MODEL_API_KEY=... evals/run.py FACTORY --url https://api.example.com/v1 --model NAME [--tasks csv,page]

The service needs an OpenAI-compatible /chat/completions. A model gets the
language guide and the list of built-in functions, writes a file, and is told
what `factory fix`, `check --strict` and `test` say, up to six times. When they
are content, tests that the model has not seen decide.

This is a test of the language and its messages. The toolchain itself never
calls a model. The key is only sent to the service that --url names. Programs
that a model wrote run without the environment, and `main` gets one folder.
Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License."""
import argparse, json, os, re, shutil, subprocess, sys, tempfile, time, urllib.error, urllib.request
from pathlib import Path

from tasks import TASKS

HERE = Path(__file__).resolve().parent
ROUNDS = 6

parser = argparse.ArgumentParser()
parser.add_argument("factory")
parser.add_argument("--check", action="store_true")
parser.add_argument("--url")
parser.add_argument("--model")
parser.add_argument("--tasks", default=",".join(TASKS))
parser.add_argument("--max-tokens", type=int, default=20000)
options = parser.parse_args()
FACTORY = str(Path(options.factory).resolve())


def factory(folder, *args):
    environment = {"PATH": os.environ.get("PATH", ""), "HOME": str(folder)}
    try:
        done = subprocess.run([FACTORY, *args], cwd=folder, env=environment, capture_output=True, text=True, timeout=60, stdin=subprocess.DEVNULL)
        return done.returncode, done.stdout + done.stderr
    except subprocess.TimeoutExpired:
        return 99, "the command took longer than a minute"


def tools(folder, task):
    """What an agent would run. Returns whether all is well, and what they said."""
    factory(folder, "fix", "sol.fact", "--write")
    for command in (["check", "sol.fact", "--strict"], ["test", "sol.fact", "--cases", "60"]):
        status, said = factory(folder, *command)
        if status:
            return False, f"$ factory {' '.join(command)}\n{said}"
    if task == "search":
        status, said = factory(folder, "prove", "sol.fact", "position")
        if status or not re.search(r"^proved +position", said, re.M):
            return False, f"$ factory prove sol.fact position\n{said}"
    return True, ""


def solved(folder, task):
    """The tests that the model has not seen."""
    if task != "files":
        (folder / "hidden.fact").write_text(f'import s from "sol.fact";\n{TASKS[task][1]}\n', "utf-8")
        return factory(folder, "test", "hidden.fact")[0] == 0
    (folder / "data").mkdir(exist_ok=True)
    (folder / "data/a.log").write_text("ERROR one\nfine\nx ERROR y ERROR\n")
    (folder / "data/b.log").write_text("fine\n")
    run = ["run", "sol.fact", "--allow-read=data", "--max-time=10000", "--"]
    first, second = factory(folder, *run, "a.log", "b.log"), factory(folder, *run, "b.log", "none.log", "a.log")
    return first[0] == 0 and "a.log 2\nb.log 0\n" in first[1] and second[0] == 1 and "b.log 0\nnone.log unreadable\na.log 2\n" in second[1]


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *_):  # which would take the key along
        return None


def ask(messages):
    body = json.dumps({"model": options.model, "messages": messages, "max_tokens": options.max_tokens}).encode()
    headers = {"Authorization": f"Bearer {os.environ['MODEL_API_KEY']}", "Content-Type": "application/json", "User-Agent": "factory-evals"}
    request = urllib.request.Request(options.url.rstrip("/") + "/chat/completions", body, headers)
    for attempt in range(5):
        try:
            with urllib.request.build_opener(NoRedirect).open(request, timeout=900) as reply:
                return json.load(reply)
        except urllib.error.HTTPError as problem:
            if problem.code not in (429, 500, 502, 503, 529) or attempt == 4:
                raise
            time.sleep(12 * (attempt + 1))


def attempt(task, system):
    messages = [{"role": "system", "content": system}, {"role": "user", "content": TASKS[task][0]}]
    result = {"model": options.model, "task": task, "rounds": 0, "accepted": False, "solved": False, "problems": [], "tokens": [0, 0]}
    start = time.monotonic()
    with tempfile.TemporaryDirectory() as name:
        folder = Path(name)
        while result["rounds"] < ROUNDS and not result["accepted"]:
            try:
                reply = ask(messages)
            except OSError as problem:
                result["cut_off"] = f"service: {type(problem).__name__} {getattr(problem, 'code', '')}".strip()
                break
            result["rounds"] += 1
            usage = reply.get("usage") or {}
            result["tokens"] = [result["tokens"][0] + usage.get("prompt_tokens", 0), result["tokens"][1] + usage.get("completion_tokens", 0)]
            text = reply["choices"][0]["message"].get("content") or ""
            blocks = re.findall(r"```[\w-]*\n(.*?)```", text, re.S)
            if not blocks:
                result["cut_off"] = "length"
                said = "There is no code block."
                result["problems"].append(["NO_CODE"])
            else:
                (folder / "sol.fact").write_text(max(blocks, key=len), "utf-8")
                result["accepted"], said = tools(folder, task)
                codes = sorted(set(re.findall(r"(?:error|warning|security|hole|fault)\[(\w+)\]", said)))
                result["problems"].append(codes or ([] if result["accepted"] else ["PROOF" if "factory prove" in said else "OTHER"]))
            messages += [{"role": "assistant", "content": text or "(empty)"}, {"role": "user", "content": said[:5000] + "\n\nRepair it. Answer with the complete file."}]
        result["solved"] = result["accepted"] and solved(folder, task)
    result["seconds"] = round(time.monotonic() - start)
    return result


if options.check:
    bad = 0
    for task in TASKS:
        with tempfile.TemporaryDirectory() as name:
            shutil.copy(HERE / "solutions" / f"{task}.fact", Path(name) / "sol.fact")
            good, said = tools(Path(name), task)
            good = good and solved(Path(name), task)
            bad += not good
            print("ok  " if good else "FAIL", task, said)
    sys.exit(bad > 0)
if not (options.url and options.model and os.environ.get("MODEL_API_KEY")):
    parser.error("give --url, --model and the variable MODEL_API_KEY, or --check")
guide = (HERE.parent / "docs/LANGUAGE.md").read_text("utf-8")
system = f"""You write programs in Factory, a language that you may not know. This is its complete description.

{guide}

# Standard library

{factory(HERE, "builtins")[1]}

Answer with the complete contents of one file in one code block, including a few tests of your own. The user runs the tools and tells you what they say."""
for task in options.tasks.split(","):
    print(json.dumps(attempt(task, system)), flush=True)
