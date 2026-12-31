# Factory

Factory is a small, statically typed language for code that AI agents write and people audit. Its toolchain is one executable written in C11 with no dependencies beyond the C library and POSIX.

An agent works in a loop: write, check, repair. Factory is built to make that loop short and its result trustworthy.

- **Signatures tell the whole truth.** A function can only touch the outside world through a capability it takes as a parameter. If there is no `FileRead` in the signature, the function cannot read a file, and neither can anything it calls.
- **Contracts are syntax.** `requires`, `ensures` and `type ... where` are checked on every call. `factory test` searches for inputs that break them and reduces what it finds to a small counterexample.
- **Errors are data.** Every diagnostic has a stable code, a node id, a span, the expected and actual types, and fixes marked `machine` or `suggestion`.
- **One way to say it.** There is one canonical layout, no shadowing, no implicit conversion, no null, no exceptions, no closures, no operator overloading and no catch-all match arm.
- **Runs can be replayed.** `--record` keeps a journal of every effect. `replay` runs the program again on the recorded answers without touching anything.

```factory
// Largest item of a list.
fn biggest(xs: List<Int>) -> Int
    requires list.length(xs) > 0
    ensures list.contains(xs, result)
{
    var best: Int = 0;
    for x in xs {
        set best = int.max(best, x);
    }
    return best;
}
```

This looks right and is wrong. The contract finds out why:

```
$ factory test biggest.fact
fail         contract biggest (11 cases)
    counterexample: {"xs":"[-1]"}
    biggest.fact:4:5: fault[ensures_failed]: `biggest` returned 0, which breaks its postcondition
    contract: list.contains(xs, result)
```

## Build

You need a C11 compiler, `make`, and Linux or another POSIX system. Factory has only been tested on Linux.

```
make
make test
make install PREFIX=$HOME/.local
```

## Use

| Command | Purpose |
| --- | --- |
| `factory check FILE [--json] [--strict]` | Types, effects, control flow and holes |
| `factory fix FILE [--write]` | Apply the fixes marked `machine` |
| `factory fmt FILE [--write]` | Canonical form |
| `factory test FILE [--json]` | Tests, properties and contract search |
| `factory run FILE [GRANT...] [-- ARG...]` | Run `main` with the authority granted |
| `factory replay FILE JOURNAL` | Run again on recorded effects |
| `factory query FILE ...` | Symbols, node types, references, impact |
| `factory edit FILE --node ID --with TEXT` | Replace one node; refused unless the result checks or has fewer errors |
| `factory rename FILE OLD NEW` | Rename a declaration and its uses in the file |
| `factory hash FILE` | Content hashes that ignore layout and comments |
| `factory schema FILE [NAME]` | JSON Schema for functions and types |

`factory help` lists every option, `factory builtins` the standard library, and `factory explain CODE` any diagnostic.

A program gets nothing it was not granted:

```
$ factory run examples/report.fact -- order.json
factory: `main` asks for authority that was not granted: FileRead (--allow-read=DIR)

$ factory run examples/report.fact --allow-read=examples -- order.json
order 7 is shipped by Ox Cart, total 4998 cents
```

## Documentation

- [docs/LANGUAGE.md](docs/LANGUAGE.md) is the whole language, short enough to put in an agent's context.
- [docs/DESIGN.md](docs/DESIGN.md) explains the decisions, the limits, and what is not built yet.
- [examples/](examples) has programs to start from.

## Status

Version 0.1.0. The language may still change. Contracts are tested, not proved: a passing search is evidence, not a guarantee. The capability system restricts Factory programs, but a program granted with `--allow-run` runs outside it with your own authority.

## Authors

Created, owned and maintained by levyn cabanero ([@vernallworksllc](https://github.com/vernallworksllc)). See [AUTHORS](AUTHORS).

## License

MIT. Copyright (c) 2026 [Vern AllWorks LLC](https://vernallworks.com). See [LICENSE](LICENSE).
