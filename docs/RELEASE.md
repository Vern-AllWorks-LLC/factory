Factory is a small language for code that AI agents write and people audit.

## Downloads

| System | File |
| --- | --- |
| Linux, glibc 2.28 or later | `factory-0.4.2-linux-x86_64.tar.gz`, `-arm64` |
| macOS 11 or later | `factory-0.4.2-macos-arm64.tar.gz`, `-x86_64` |
| Windows 10 1903 or later | `factory-0.4.2-windows-x86_64.zip`, `-arm64` |
| Android 7 or later | `factory-0.4.2-android.tar.gz` for adb and Termux, `factory-0.4.2.aar` for apps (Android 8 or later) |
| iOS 13 or later | `factory-0.4.2-ios.xcframework.zip` for apps |
| Python 3.8 or later | `factory_lang-0.4.2-*.whl` |
| Java 11 or later | `factory-java-0.4.2.jar` |
| Node.js 18 or later | `factory-lang-0.4.2.tgz`, for `npm install` |

The archives have the `factory` program, the C library with headers, documentation, samples, and the interfaces for Bash, PowerShell and PHP. `SHA256SUMS` lists the checksums.

The programs are not signed by Apple or Microsoft. On macOS, clear the download mark with `xattr -d com.apple.quarantine factory`. On Windows, choose "More info" and "Run anyway", or build from source.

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
