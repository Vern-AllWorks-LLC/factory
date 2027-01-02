Factory is a small language for code that AI agents write and people audit.

## Downloads

| System | File |
| --- | --- |
| Linux, glibc 2.28 or later | `factory-0.6.2-linux-x86_64.tar.gz`, `-arm64` |
| macOS 11 or later | `factory-0.6.2-macos-arm64.tar.gz`, `-x86_64` |
| Windows 10 1903 or later | `factory-0.6.2-windows-x86_64.zip`, `-arm64` |
| Android 7 or later | `factory-0.6.2-android.tar.gz` for adb and Termux, `factory-0.6.2.aar` for apps (Android 8 or later) |
| iOS 13 or later | `factory-0.6.2-ios.xcframework.zip` for apps |
| Python 3.8 or later | `factory_lang-0.6.2-*.whl` |
| Java 11 or later | `factory-java-0.6.2.jar` |
| Node.js 18 or later | `factory-lang-0.6.2.tgz`, for `npm install` |

The archives have the `factory` program, the C library with headers, documentation, samples, and the interfaces for Bash, PowerShell and PHP. `SHA256SUMS` lists the checksums.

The programs are not signed by Apple or Microsoft. On macOS, clear the download mark with `xattr -d com.apple.quarantine factory`. On Windows, choose "More info" and "Run anyway", or build from source.

## New in 0.6.2

**Faster work with small values.** Short texts, pairs and small records take one piece of memory instead of two. The word count sample takes a third less time, both in a native program and with `factory run`, and making a page from notes a little less.

**Faster calls.** A native program that mostly calls functions, such as the Fibonacci numbers, takes a third less time.

[docs/BENCHMARKS.md](https://github.com/Vern-AllWorks-LLC/factory/blob/main/docs/BENCHMARKS.md#factory-and-rust) shows how the versions since 0.5.1 compare with Rust. Native programs now take 2 to 4.5 times as long in this comparison, and all tables were measured again.

**Repaired.** `\u{0}` in the name of a test or the path of an import is now an error. What followed it was ignored, and `factory fmt` removed it.

**What can be noticed**

- Programs have to be built again to become faster. Results, counted steps and limits are the same.
- Memory for small values is used again within a run or task, but only returned to the system when that ends.

## New in 0.6.1

**Large maps.** A new key moved all entries after it, so a map took time with the square of its size. Now only a small part moves. A native program makes a map of 100,000 different keys in 0.04 seconds instead of 1.5, and one of a million in about a second instead of minutes.

**Faster text and lookups**

- Counting words, as in the sample, takes a little more than half the time in a native program, and a quarter less with `factory run`.
- Reading a key of a map and then writing it, as in counting, takes a little more than half the time.
- Regular expressions skip what no match can begin with, and patterns such as `[a-z]+` or `\d+` have a path of their own.

[docs/BENCHMARKS.md](https://github.com/Vern-AllWorks-LLC/factory/blob/main/docs/BENCHMARKS.md#factory-and-rust) shows how these versions compare with Rust in time and memory.

Programs have to be built again to become faster. Changing large maps and searching text count fewer steps than before. Results are the same.

## New in 0.6.0

**Faster native programs.** Programs made with `factory build` that compute are 1.5 to 6 times as fast as with 0.5.1. They take 2.5 to 8 times as long as the same programs in Rust. [docs/BENCHMARKS.md](https://github.com/Vern-AllWorks-LLC/factory/blob/main/docs/BENCHMARKS.md#programs-that-compute) has seven of them in seven languages.

- Calls, `list.set`, `list.push` and the functions for maps no longer take a detour through the runtime.
- Loops look at the step limit once a round, as long as it is far away. It is still reached at exactly the same step and place.

**Smaller lists.** A list of `Int` or `Float` takes 8 bytes for an item and a list of `Bool` one, instead of 16. This holds for `factory run` too.

**Repaired.** A native program that ran out of steps could report the place of an earlier operation.

**What can be noticed**

- Programs have to be built again to become faster.
- Steps partly stand for memory, so programs with lists of numbers count up to a few percent fewer. Results are the same.
- With a time limit or a deadline, a loop in a native program looks at the clock once a round.

## New in 0.5.1

- `factory test` no longer ends with `internal error: unhandled fault` when the contract search finds a text, a list or another compound value for which a function never ends or takes too many steps. It reports the counterexample, and looks for a smaller one first.
- The README links to [factory-faster](https://github.com/Vern-AllWorks-LLC/factory-faster), a separate tool that asks a language model for a faster version of a function and checks the answer.

## New in 0.5.0

**Shorter code**

- `match` and `if` can give a value: `let n: Int = match o { Some(x) => x, None => 0 };`, also after `return` and `set`.
- `match` works on `Text` and `Int`, with a last `_` for everything else.
- The formatter puts short branches on one line, and breaks long conditions before `&&` and `||`. **Existing files have to be formatted once**, with `factory fmt . --write`. Until then, `check --strict` fails on their layout.

**Whole projects**

- `check`, `test`, `prove`, `fmt` and `fix` take a folder.
- `factory rename`, `query refs` and `query impact` cover all files of the project.
- `factory edit` refuses a change that breaks another file, and `factory edit --batch` changes several files at once, all or none. The MCP server has this as `edit_files`.

**Library**

- Regular expressions whose time only grows with the length of the text: `regex.matches`, `find`, `find_all` and `replace`. Patterns in the code are checked with the program.
- Dates: `date.format`, `parse`, `parts`, `from_parts` and `weekday`.
- `result.is_ok`.
- `factory add URL` copies shared files into the project and tells what they may do. Nothing runs, and imports are pinned.

**Faster and clearer**

- Loops over the characters of a text no longer make a list. With this and regular expressions, the word count sample takes 128 ms instead of 318.
- `factory fix` repairs `=> return x,`, a `match` that gives a value as the last line, and names that a loop or branch does not use.

A program with a record of its own called `DateParts` has to rename it.

The recorded results of the model tests, `evals/results.jsonl`, were missing from 0.4.2 and are now included.

## New in 0.4.2

- Counting in a map is many times faster. `set m = map.set(m, k, option.or(map.get(m, k), 0) + 1)` copied the whole map each time, and now changes it in place. The same holds for `map.remove`, `list.set` and `list.push`.
- [docs/BENCHMARKS.md](https://github.com/Vern-AllWorks-LLC/factory/blob/main/docs/BENCHMARKS.md) compares the samples with the same programs in C++, Rust, Go, Java, TypeScript and Python. The programs are in `benchmarks/`.
- [docs/MODELS.md](https://github.com/Vern-AllWorks-LLC/factory/blob/main/docs/MODELS.md) describes how language models were tested with Factory. The test is in `evals/`.

## New in 0.4.1

- Clearer answers to habits from other languages, found by giving the language to models of six companies: `let mut`, texts in single quotes, branches without braces, `match` on texts or as a value, methods such as `is_err()`, `.value` of an `Option`, `forall` and `==>` in conditions, reserved words as names, and importing the standard library. `factory fix` repairs what has one clear meaning. The language guide has a table of them.
- `factory prove` understands `option.or` and `result.or`, and says when a condition cannot be proved because it calls a function without `ensures`.
- `factory check` no longer suggests functions that do not exist, such as `result.is_err`.
- On systems that let everyone write to new files, other users could change the cache of tests and proofs, and the answers kept from cve.org. They can now only be written by their owner. A source file that is rewritten with `--write` keeps its permissions.

## New in 0.4.0

- `check`, `run` and `build` look for common vulnerabilities in the code. With `FACTORY_SECURITY=advanced`, cve.org is asked about the software that the program uses.
- Can be used from TypeScript, PHP, Bash and PowerShell, and from any other language with `factory serve` and `factory call`.
- Sample projects, in `samples/`.
- `json.field`, `json.items`, `url.encode`, `url.decode`, `html.escape`, `html.unescape` and `float.format`.

## Security fixes in 0.4.0

- Decoding `{"": ...}` as a `Result` crashed the program. Anything that decodes a `Result` from JSON it does not control should be updated.
- On macOS, a program started by `process.run` that ended without reading its input could end Factory too.
- `random.int` without a seed now takes its numbers from the operating system. They were predictable before to someone who saw enough of them, so replace passwords and tokens that were made with it.
- The `factory` program, and programs made with `factory build`, use the usual defences of compilers and linkers.
