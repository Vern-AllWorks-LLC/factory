# The samples in other languages

The nine programs of [samples/](../samples), written again in C++, Rust, Go, Java, TypeScript and Python, to check and compare what they cost to run. The results are in [docs/BENCHMARKS.md](../docs/BENCHMARKS.md).

| Folder | Built with | Needs besides the standard library |
| --- | --- | --- |
| [cpp](cpp) | `g++ -std=c++20 -O2` | libcurl, nlohmann-json |
| [rust](rust/src/bin) | `cargo build --release` | `rand`, `serde`, `serde_json`, `ureq`, `url` |
| [go](go) | `go build` | |
| [java](java) | `javac`, JDK 21 | Gson |
| [typescript](typescript) | nothing, Node.js 22.18 or later runs it | |
| [python](python) | nothing, Python 3.10 or later | |

Try one, for example `python3 benchmarks/python/weather.py 10001` or `node benchmarks/typescript/bottles.ts 3`.

## Check and measure

```
benchmarks/bench.py build/factory --check               all programs must do the same
benchmarks/bench.py build/factory --only rust,python    measure some of them
benchmarks/chart.py                                     draw the charts and fill in the tables
```

`bench.py` lists what it needs, and leaves out languages whose tools are missing. Gson is given as `GSON=path/to/gson.jar`.

- `--check` gives every program the same input, right and wrong, and compares output, exit status and written files with those of the Factory sample. For the password generator and the game, which are random, it checks the form. This runs on every change.
- Programs that use the network get made-up answers from a small server in `data.py`. Only the addresses in a copy of each program are changed for this.
- `measure.c` starts each program and reads from the system what it used. `strace` counts processes, threads and system calls in a run of its own, which is not timed.
- `results.json` has all numbers.

## Programs that compute

[compute/](compute) has eight small computations, in one program for each language. `compute.py` builds them, checks that the answers are the same, and measures them:

```
benchmarks/compute.py build/factory --check             small sizes, only the answers
benchmarks/compute.py build/factory                     writes compute.json, for chart.py
```

They need nothing besides the standard library of each language.

`versions.py` compares versions of Factory with each other and with Rust, in these computations and two samples:

```
benchmarks/versions.py 0.6.0=old/factory next=build/factory     writes versions.json, for chart.py
```

The programs were written for this comparison in the usual style of each language, by the same author as the samples: an AI model. Improvements are welcome if they keep the programs as someone would normally write them.
