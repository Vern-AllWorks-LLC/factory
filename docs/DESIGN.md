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

`proved` means: for every input that meets the preconditions, the function finishes, does not fault, and meets its contract. Every function it depends on is proved too. Two things are left out. Limits on steps, memory, time and call depth are set by whoever runs the program, and can stop anything. And effects wait for the outside world, which may keep them waiting for as long as their timeout.

## Why a proof can be believed

The search for proofs is long and full of heuristics, so it is not trusted. For each condition it must produce a certificate: a list of small steps that ends in a contradiction. `src/verify.c` checks every step with a handful of rules and shares no reasoning with the search. If it turns a certificate down, there is no proof.

What remains to be trusted is that checker and the translation from code to conditions in `src/prove.c`. The first is attacked by `tests/verify_test.c`, which makes problems small enough to settle by trying every value, and offers the checker certificates that are damaged or belong to other problems. The second is checked against reality: every proved function that can be run without capabilities is also run on generated inputs, and if one fails, it is reported as a mistake in the prover and not as proved. The fuzzer does the same with random functions.

This is strong evidence, and not a machine-checked proof of the prover.

## Parallel tasks share nothing

Each task has a heap of its own. Arguments are copied in and results are copied out, so there are no locks in programs and no races to find. The cost is the copying, which suits tasks that wait or compute more than they carry.

Determinism follows from a few rules. Every task gets the same limits, whatever the others have used. Results, output and faults are taken in the order of the tasks. Random numbers and journal entries belong to a task, named by its position in the tree of tasks, so a replay gives each task its own answers in any schedule.

A deadline is the one place where time decides, so it needs a `Clock`, and its outcome is a value that the program must handle. Which tasks were late is written to the journal like any other effect.

## Streams are lists that arrive

`net.stream` returns a `List`, and a `for` loop over it receives each event as it happens, just as a loop over `int.range` builds no list. There is no stream object to hold, close or forget: the exchange belongs to the loop and ends with it.

## Native programs carry their source

`factory build` turns each function into a C function with the same steps in the same order, and links it with the same runtime that the interpreter uses. Limits, faults, contracts, journals and JSON are therefore the same, which the test suite checks by comparing whole outputs. The program contains its own source and checks it again when it starts, which takes milliseconds, because types and locations come from there. The grants are fixed when it is built: its command line belongs to the program. Building needs a C compiler; running does not.

## The language server keeps no state

It holds the text of open files. Each request loads and checks the program afresh in a child process, so an answer cannot be stale and a crash cannot end the session.

## Other languages are hosts, not guests

A Factory program can be embedded in a program written in another language, and that program can offer it functions. Factory cannot load foreign code by itself. If it could, a signature would no longer tell what a function can do, since native code can do anything.

So a foreign function is an effect like any other. It is reached through a capability, `Host`, which appears in the signature of everything that uses it. Its arguments and answers have declared types and are checked, it can have contracts, and its calls are journaled and can be replayed. All data crosses as JSON: slower than sharing memory, but neither side can damage the other through it.

Languages without an easy way to call C start `factory serve` and exchange lines with it: a word, then JSON, with tabs between. That is slower to start, and needs nothing to be compiled.

A callback runs on the thread that made the call, while the program runs on a thread of its own. Many languages only allow calls into them from a thread they know.

## Networking uses what the system trusts

TLS should come from a library that is maintained for it. On Windows that is WinHTTP. Elsewhere Factory loads libcurl when a program makes its first request, so it is not needed to build or for anything else. Factory reads the host from the URL itself, and accepts only forms that no other parser could read differently.

## The security scan is part of checking

A scan that has to be asked for is run too late or not at all, so the default one is always on, works offline and costs no noticeable time. It knows the language, which makes simple rules useful: effects are visible, texts are put together with one operator, and there is no reflection. It is still a set of rules and not a proof. A finding can be accepted, but only with a reason, which stays next to the code.

The advanced scan sends requests to another party, so it is a choice. cve.org can filter by version, but most records lack the data for it: a query for a curl release with dozens of known flaws found none. So Factory searches by name and compares the version ranges in each record itself. In a comparison with curl's own list for release 8.3.0, this found 58 of 62. Records without usable versions are not counted.

Programs are only started to ask for their version if they are in a fixed list. Otherwise checking a program could run whatever it names.

## A value from `match` is a statement in disguise

`return match x { A => 1, B => 2 };` is kept as the statement that it stands for, a `match` whose branches return. Only the formatter knows the difference. So the interpreter, the compiler and the prover treat both alike, and cannot disagree. This is also why such a `match` can only stand where a statement can, right after `return` or `=`: in the middle of an expression, it would need another meaning, and be harder to read.

There is no catch-all for variants, so that adding one shows every place that has to deal with it. Texts and numbers cannot be listed in full, so there `_` is required.

## Patterns cannot be made to hang

A regular expression is followed in all its readings at once, a character at a time. That rules out references to groups and lookaround. In return nobody who controls a text, or even the pattern, can make a program take exponential time, which is a common way to stop a service.

## Packages are copied, not linked

`factory add` copies files into the project. There is no registry, no install script and no version that resolves differently tomorrow. What is used can be read next to what uses it, and its signatures tell what it may do.

## Checking is not incremental, tests and proofs are

Checking everything takes about 0.6 seconds for 280,000 lines, most of it spent on reading and comparing the layout, so there is little for a cache to save. Tests and proofs take longer. With `--cache DIR` they are skipped when a hash of the declaration, everything it depends on and the settings has passed before. Anyone who can write to that folder can make a test look as if it passed.

## Boundaries of the toolchain

These are deliberate, and contributions should respect them.

- The toolchain never calls a machine learning model, builds a prompt or ranks generated code. Fixes are computed from the syntax tree and types.
- Recording happens only at the built-in functions that have effects. Factory does not modify or trace machine code, take snapshots of a process, or step backwards. A replay is a fresh run from the start.
- Parallel tasks have no shared variables, and there are no types or rules for merging changes made by different tasks. The order of memory accesses is never recorded, because it cannot matter.
- A proof that a loop ends rests on one measure that gets smaller, or a fixed list of them compared from the first. Arguments that combine several unordered measures are not used.
- There is no coverage display derived from execution traces.
- There is no decoder that constrains a model's output to the grammar or the types.

The ideas underneath are long established: design by contract (Eiffel), effect systems (FX), capabilities (Dennis and Van Horn), generated tests (QuickCheck), typed holes (Agda), hash-linked content (Merkle trees, Nix, Unison), compiler fix-its, symbolic execution (King), loop invariants (Floyd and Hoare), Fourier-Motzkin elimination, termination by decreasing measures (Turing and Floyd), certificates for untrusted provers (de Bruijn), fork-join parallelism without shared state (Occam, Erlang) and cached test results (Vesta, Bazel).

## Limits worth knowing

- Renaming in an editor changes the open file and those that it imports. `factory rename` also finds the files that import it. An import with a hash has to be pinned again after a change to its file.
- Every project-wide command looks at all files, which takes about a millisecond for each.
- Hashes cover names, so renaming a function changes its hash and those of its dependents.
- `map.set` is linear in the size of the map when it inserts a new key. Changing a map or list copies it, unless the statement replaces the variable that holds it, as `set m = map.set(m, k, v);` does, and nothing else holds it.
- A process started by `process.run` is not sandboxed. It gets the granted variables and the few that programs need to run, such as `PATH`. Requests follow proxy settings of the system.
- An upload is streamed from a file. A body made on the way has to be written to a file first.
- On Windows, `.` and `..` in the path of a URL are resolved before it is sent. Names that the system treats specially, such as `CON` or `a:b`, are refused. Batch files cannot be run, because the command interpreter reads their arguments by its own rules.
- A native program shows its source to anyone who looks inside it.
- Generic functions are copied for each set of types they are used with, up to 2,000 copies in a program.
- A journal contains everything the program read and sent, including credentials in request headers. It is created readable by its owner only.
