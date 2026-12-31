# Design notes

## What drove the design

When an agent is the author, typing is cheap, context is scarce, checking is the bottleneck, and the code runs with real authority. Each decision below follows from one of those.

| Goal | Decision |
| --- | --- |
| Reason locally | Signatures state types, effects and contracts. No globals, shadowing, closures, macros or methods. |
| Catch mistakes early | Static types, exhaustive `match`, no null, no undefined behaviour, checked arithmetic. |
| Repair cheaply | Diagnostics as JSON with stable codes, node ids and fixes. Holes let an unfinished program check. |
| Keep generation regular | One form per idea and one canonical layout. |
| Limit authority | Capabilities are parameters, granted by the user and narrowed by code. Runs have step and memory limits. |
| Trust results | Contracts in the language, generated tests with small counterexamples, and proofs. |
| Debug after the fact | A journal of effects that can be replayed. |
| Edit safely | Edits address syntax tree nodes and are checked before the file changes. |

## Text stays the source

A program could be stored as a typed graph, with text as one view of it. Factory keeps text as the source, because models already write text well and people have to review it. The structural view is derived: `factory ast`, `query` and `edit` work on nodes and types. A canonical layout makes the two views interchangeable.

## Capabilities instead of effect annotations

A separate list of effects would repeat what the parameters already say. Capabilities can be passed only as arguments and never stored or returned, so the parameters are the effect list. That is why the language has no function values: a closure could hide a capability.

## What a proof means

Contracts are always checked when code runs, whatever else is known about them. `factory test` looks for inputs that break them. `factory prove` tries to show that there are none.

It runs each function on unknown values, one path at a time, and collects what must be true on the path. Each condition that could fail is proved by showing that its opposite contradicts those facts. The solver splits cases and eliminates variables from linear inequalities over the integers. It has a fixed budget per function and answers `unknown` when that runs out.

`proved` means: if the function returns, it met its contract, and it did not fault on the way. It does not say that the function returns, and it leaves out the limits on steps, memory and call depth. A call is taken to have met its `ensures`, so nothing counts as proved unless every function it depends on is proved too. The prover itself is ordinary C code and has not been verified. The fuzzer in `tests/fuzz.py` writes random functions and checks that testing never refutes a proof.

## Parallel tasks share nothing

Each task has a heap of its own. Arguments are copied in and results are copied out, so there are no locks in programs and no races to find. The cost is the copying, which suits tasks that wait or compute more than they carry.

Determinism follows from a few rules. Every task gets the same limits, whatever the others have used. Results, output and faults are taken in the order of the tasks. Random numbers and journal entries belong to a task, named by its position in the tree of tasks, so a replay gives each task its own answers in any schedule.

## Networking uses libcurl

TLS should come from a library that is maintained for it. Factory loads libcurl when a program makes its first request, so it is not needed to build or for anything else. Factory reads the host from the URL itself, and accepts only forms that no other parser could read differently.

## Checking is not incremental, tests and proofs are

Checking everything takes about 0.6 seconds for 280,000 lines, most of it spent on reading and comparing the layout, so there is little for a cache to save. Tests and proofs take longer. With `--cache DIR` they are skipped when a hash of the declaration, everything it depends on and the settings has passed before. Anyone who can write to that folder can make a test look as if it passed.

## Boundaries of the toolchain

These are deliberate, and contributions should respect them.

- The toolchain never calls a machine learning model, builds a prompt or ranks generated code. Fixes are computed from the syntax tree and types.
- Recording happens only at the built-in functions that have effects. Factory does not modify or trace machine code, take snapshots of a process, or step backwards. A replay is a fresh run from the start.
- Parallel tasks have no shared variables, and there are no types or rules for merging changes made by different tasks. The order of memory accesses is never recorded, because it cannot matter.
- There is no coverage display derived from execution traces.
- There is no decoder that constrains a model's output to the grammar or the types.

The ideas underneath are long established: design by contract (Eiffel), effect systems (FX), capabilities (Dennis and Van Horn), generated tests (QuickCheck), typed holes (Agda), hash-linked content (Merkle trees, Nix, Unison), compiler fix-its, symbolic execution (King), loop invariants (Floyd and Hoare), Fourier-Motzkin elimination, fork-join parallelism without shared state (Occam, Erlang) and cached test results (Vesta, Bazel).

## Not built

- Native code. The evaluator walks the syntax tree.
- A language server. The MCP server and the command line offer the same queries.
- Deadlines for whole tasks. Effects that wait have timeouts, and steps are limited.
- Streaming HTTP and binary data. `Text` is Unicode, so a response that is not UTF-8 is an error.

## Limits worth knowing

- `rename` and `edit` change one file. Uses in files that import it are not updated.
- Hashes cover names, so renaming a function changes its hash and those of its dependents.
- `map.set` is linear in the size of the map when it inserts a new key.
- A process started by `process.run` is not sandboxed. It gets `PATH`, `HOME`, `LANG` and the granted variables. libcurl follows proxy settings in the environment.
- Generic functions are copied for each set of types they are used with, up to 2,000 copies in a program.
- A journal contains everything the program read and sent, including credentials in request headers. It is created readable by its owner only.
