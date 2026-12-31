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
| Trust results | Contracts in the language, generated tests and small counterexamples. |
| Debug after the fact | A journal of effects that can be replayed. |
| Edit safely | Edits address syntax tree nodes and are checked before the file changes. |

## Text stays the source

A program could be stored as a typed graph, with text as one view of it. Factory keeps text as the source, because models already write text well and people have to review it. The structural view is derived: `factory ast`, `query` and `edit` work on nodes and types. A canonical layout makes the two views interchangeable.

## Capabilities instead of effect annotations

A separate list of effects would repeat what the parameters already say. Capabilities can be passed only as arguments and never stored or returned, so the parameters are the effect list. That is why the language has no function values: a closure could hide a capability.

## Contracts are tested, not proved

Contracts are checked when code runs, and `factory test` looks for inputs that break them. Nothing here is a proof. Calls with literal arguments are the one case decided by `factory check`.

## Boundaries of the toolchain

These are deliberate, and contributions should respect them.

- The toolchain never calls a machine learning model, builds a prompt or ranks generated code. Fixes are computed from the syntax tree and types.
- Recording happens only at the built-in functions that have effects. Factory does not modify or trace machine code, take snapshots of a process, or step backwards. A replay is a fresh run from the start, on one thread.
- There is no coverage display derived from execution traces.
- There is no decoder that constrains a model's output to the grammar or the types.

The ideas underneath are long established: design by contract (Eiffel), effect systems (FX), capabilities (Dennis and Van Horn), generated tests (QuickCheck), typed holes (Agda), hash-linked content (Merkle trees, Nix, Unison) and compiler fix-its.

## Not built yet

- Concurrency. Evaluation is sequential and deterministic. Structured tasks with budgets and cancellation would have to keep both properties under replay.
- Static proof of contracts.
- Network access. `process.run` with a granted program such as `curl` is the current route.
- User-defined generics.
- Incremental checking. The whole program is checked each time, which takes milliseconds at current sizes.
- A language server or MCP server. The command line is the interface.
- Native code. The evaluator walks the syntax tree.

## Limits worth knowing

- `rename` and `edit` change one file. Uses in files that import it are not updated.
- Hashes cover names, so renaming a function changes its hash and those of its dependents.
- `map.set` is linear in the size of the map when it inserts a new key.
- A process started by `process.run` is not sandboxed. It gets `PATH`, `HOME`, `LANG` and the granted variables.
- A journal contains everything the program read. It is created readable by its owner only.
