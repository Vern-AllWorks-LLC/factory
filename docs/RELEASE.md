Factory is a small language for code that AI agents write and people audit.

## Downloads

| System | File |
| --- | --- |
| Linux, glibc 2.28 or later | `factory-0.3.0-linux-x86_64.tar.gz`, `-arm64` |
| macOS 11 or later | `factory-0.3.0-macos-arm64.tar.gz`, `-x86_64` |
| Windows 10 1903 or later | `factory-0.3.0-windows-x86_64.zip`, `-arm64` |
| Android 7 or later | `factory-0.3.0-android.tar.gz` for adb and Termux, `factory-0.3.0.aar` for apps (Android 8 or later) |
| iOS 13 or later | `factory-0.3.0-ios.xcframework.zip` for apps |
| Python 3.8 or later | `factory_lang-0.3.0-*.whl` |
| Java 11 or later | `factory-java-0.3.0.jar` |

The archives have the `factory` program, the C library with headers, documentation and examples. `SHA256SUMS` lists the checksums.

The programs are not signed by Apple or Microsoft. On macOS, clear the download mark with `xattr -d com.apple.quarantine factory`. On Windows, choose "More info" and "Run anyway", or build from source.

## New in 0.3.0

- Runs on Windows, macOS, Android and iOS as well as Linux.
- Can be used from C, C++, Python, Java, Go, Rust, Perl and Swift. See `docs/EMBEDDING.md`.
- `foreign fn` declares a function that the host program provides.
- `net.upload` sends a file of any size, and `file.append` adds to a file.
- `console.read_line` ends when a deadline passes.
