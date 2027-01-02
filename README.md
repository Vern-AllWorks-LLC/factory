# Factory

Factory is a small, statically typed language for code that AI agents write and people audit. Its toolchain is one executable written in C11 with no dependencies. It runs on Linux, macOS, Windows, Android and iOS, and can be used from C, C++, Python, Java, Go, Rust, Perl, Swift, TypeScript, PHP, Bash and PowerShell.

An agent works in a loop: write, check, repair. Factory is built to make that loop short and its result trustworthy.

- **Signatures tell the whole truth.** A function can only touch the outside world through a capability it takes as a parameter. If there is no `FileRead` in the signature, the function cannot read a file, and neither can anything it calls.
- **Contracts are syntax.** `requires`, `ensures` and `type ... where` are checked on every call. `factory test` searches for inputs that break them and reduces what it finds to a small counterexample. `factory prove` shows that some can never be broken, and that the code finishes.
- **Errors are data.** Every diagnostic has a stable code, a node id, a span, the expected and actual types, and fixes marked `machine` or `suggestion`.
- **One way to say it.** There is one canonical layout, no shadowing, no implicit conversion, no null, no exceptions, no closures, no operator overloading and no catch-all match arm.
- **Tasks run in parallel without races.** They share nothing, and the result never depends on scheduling.
- **Common vulnerabilities are found while checking.** Injection, secrets in the code and connections without encryption are reported by default. An advanced scan asks [cve.org](https://www.cve.org) about the software that a program uses.
- **Runs can be replayed.** `--record` keeps a journal of every effect. `replay` runs the program again on the recorded answers without touching anything.

```factory
// Largest item of a list.
fn biggest(xs: List<Int>) -> Int
    requires list.length(xs) > 0
    ensures list.contains(xs, result)
{
    var best: Int = 0;
    for x in xs { set best = int.max(best, x); }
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

Start from the first item instead, and state what the loop keeps true:

```factory
fn biggest(xs: List<Int>) -> Int
    requires list.length(xs) > 0
    ensures result >= list.at(xs, 0)
{
    var best: Int = list.at(xs, 0);
    for i in int.range(1, list.length(xs))
        invariant best >= list.at(xs, 0)
    {
        set best = int.max(best, list.at(xs, i));
    }
    return best;
}
```

```
$ factory prove biggest.fact
proved   biggest (6 conditions)
1 proved, 0 unknown
```

## Install

[Download](https://github.com/Vern-AllWorks-LLC/factory/releases/latest) an archive for Linux, macOS, Windows or Android, unpack it, and put `factory` on your `PATH`. Every release is built and tested on the system it is for.

The programs are not signed by Apple or Microsoft. On macOS, clear the download mark with `xattr -d com.apple.quarantine factory`.

HTTP requests need libcurl on Linux, which most systems have. macOS and Windows need nothing more.

### From source

You need GCC or Clang and `make`, and on Windows the UCRT64 environment of MSYS2.

```
make
make test
make install PREFIX=$HOME/.local
```

## Use

| Command | Purpose |
| --- | --- |
| `factory check FILE [--json] [--strict]` | Types, effects, control flow, holes and vulnerabilities |
| `factory fix FILE [--write]` | Apply the fixes marked `machine` |
| `factory fmt FILE [--write]` | Canonical form |
| `factory test FILE [--json]` | Tests, properties and contract search |
| `factory prove FILE [NAME] [--json]` | Show that contracts hold for every input |
| `factory run FILE [GRANT...] [-- ARG...]` | Run `main` with the authority granted |
| `factory replay FILE JOURNAL` | Run again on recorded effects |
| `factory build FILE --output OUT [GRANT...]` | Make a native program |
| `factory call FILE FUNCTION [ARGUMENTS]` | Call one function, with JSON in and out |
| `factory query FILE ...` | Symbols, node types, references, impact |
| `factory edit FILE --node ID --with TEXT` | Replace one node; refused unless the result checks or has fewer errors |
| `factory edit --batch EDITS` | Several changes at once, in any files: all or none |
| `factory rename FILE OLD NEW` | Rename a declaration and its uses in all files of the project |
| `factory add URL [--write]` | Copy a shared file into the project, and tell what it may do |
| `factory hash FILE` | Content hashes that ignore layout and comments |
| `factory schema FILE [NAME]` | JSON Schema for functions and types |
| `factory mcp [GRANT...]` | Serve these commands to an agent over MCP |
| `factory lsp` | Serve an editor: diagnostics, hover, navigation, rename, fixes, completion |

`check`, `test`, `prove`, `fmt` and `fix` also take a folder. `factory help` lists every option, `factory builtins` the standard library, and `factory explain CODE` any diagnostic.

A program gets nothing it was not granted:

```
$ factory run examples/report.fact -- order.json
factory: `main` asks for authority that was not granted: FileRead (--allow-read=DIR)

$ factory run examples/report.fact --allow-read=examples -- order.json
order 7 is shipped by Ox Cart, total 4998 cents
```

### Security scan

`check`, `run`, `build`, the language server and the MCP server look for vulnerabilities in the code. Findings are warnings, so `check --strict` fails on them.

```
$ factory check page.fact
page.fact:2:20: security[HTML_INJECTION]: this text can add scripts to the page; escape it (CWE-79)
    fix (suggestion): wrap it in `html.escape`
```

The variable `FACTORY_SECURITY` chooses the scan:

| Value | Scan |
| --- | --- |
| `default`, or not set | Looks at the code. Nothing is sent anywhere. |
| `advanced` | With `check`, `fix` and `build`, also asks cve.org which published vulnerabilities apply to the software the program uses, and `fix` applies the repairs that the scan suggests |

[docs/LANGUAGE.md](docs/LANGUAGE.md#security-scan) lists what is found and how to accept a finding.

### With an agent

`factory mcp` is a Model Context Protocol server on standard input and output. Start it in the folder to work on. It serves files in that folder only, and programs run through it get only the grants on its command line. For Claude Code:

```
claude mcp add factory -- factory mcp --allow-read=data
```

### From another language

```python
import factory_lang

shop = factory_lang.load("shop.fact")
shop.host["price"] = lambda sku: 25
shop.call("total", lines=[{"sku": "bolt", "count": 4}])   # {'Ok': 100}
```

[docs/EMBEDDING.md](docs/EMBEDDING.md) shows the same for C, C++, Java, Go, Rust, Perl, Swift, TypeScript, PHP, Bash and PowerShell.

### In an editor

Configure `factory lsp` as the language server for `.fact` files. In Neovim:

```
vim.filetype.add({ extension = { fact = "factory" } })
vim.api.nvim_create_autocmd("FileType", {
  pattern = "factory",
  callback = function() vim.lsp.start({ name = "factory", cmd = { "factory", "lsp" } }) end,
})
```

### As a native program

```
$ factory build examples/report.fact --output report --allow-read=examples
$ ./report order.json
order 7 is shipped by Ox Cart, total 4998 cents
```

The program needs neither Factory nor a compiler to run. Its grants are fixed when it is built. Folders are found from where it is started.

### In a build

`factory test` and `factory prove` take `--cache DIR` and skip whatever passed before and has not changed, along with everything it depends on.

## Documentation

- [docs/LANGUAGE.md](docs/LANGUAGE.md) is the whole language, short enough to put in an agent's context.
- [docs/EMBEDDING.md](docs/EMBEDDING.md) covers use from other languages.
- [docs/DESIGN.md](docs/DESIGN.md) explains the decisions, the limits, and what is not built yet.
- [docs/MODELS.md](docs/MODELS.md) shows how well language models write Factory, and what was changed after testing it with them.
- [docs/BENCHMARKS.md](docs/BENCHMARKS.md) compares the samples, and programs that compute, with the same programs in six other languages: time, memory, processes and size. It also shows how versions of Factory [compare with Rust](docs/BENCHMARKS.md#factory-and-rust).
- [samples/](samples) has small projects: a weather forecast, news headlines, a to-do list and more.
- [examples/](examples) has single programs that show a feature each.

## Related projects

These are separate from Factory, which never calls a model itself.

- [factory-faster](https://github.com/Vern-AllWorks-LLC/factory-faster) asks a language model to make a function faster, and takes the answer only if it returns the same on generated inputs and needs less time.
- [factory-improve](https://github.com/Vern-AllWorks-LLC/factory-improve) is the experiment behind it, with the plan and all results: whether a loop that proposes, verifies and measures does better than one plain request. It did not.

## Status

Version 0.6.0. The language may still change. A passing search for counterexamples is evidence, not a guarantee. `factory prove` covers every input and shows that the code finishes, as set out in [docs/DESIGN.md](docs/DESIGN.md#what-a-proof-means). It often answers "unknown". The capability system restricts Factory programs, but a program granted with `--allow-run` runs outside it with your own authority.

## Authors

Created, owned and maintained by levyn cabanero ([@vernallworksllc](https://github.com/vernallworksllc)). See [AUTHORS](AUTHORS).

## License

MIT. Copyright (c) 2026 [Vern AllWorks LLC](https://vernallworks.com). See [LICENSE](LICENSE).
