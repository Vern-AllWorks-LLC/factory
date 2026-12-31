# Using Factory from other languages

A program in another language can load a Factory program, call its functions, and provide functions to it. Everything that crosses the border is JSON, in the form that `json.encode` uses, and is checked against the declared types on the Factory side.

| Language | Where | How to get it |
| --- | --- | --- |
| C | `src/factory.h` | Library in the downloads, or `make lib` |
| C++17 | `bindings/cpp/factory.hpp` | One header, and the C library |
| Python 3.8+ | `bindings/python` | Wheel in the downloads |
| Java 11+ | `bindings/java` | Jar for Linux, macOS and Windows, or AAR for Android 8+ |
| Go 1.21+ | `bindings/go` | `go get github.com/Vern-AllWorks-LLC/factory/bindings/go`; needs a C compiler |
| Rust | `bindings/rust` | `factory-lang = { git = "https://github.com/Vern-AllWorks-LLC/factory" }`; needs a C compiler |
| Perl 5 | `bindings/perl` | `perl Makefile.PL && make && make install`, on Windows with `mingw32-make`; needs a C compiler |
| TypeScript, JavaScript | `bindings/typescript` | npm package in the downloads, for Node.js 18+; needs `factory` |
| PHP 7.4+ | `bindings/php` | In the downloads; needs `factory` and `proc_open` |
| Bash 3.2+ | `bindings/bash/factory.sh` | One file, in the downloads; needs `factory`, and on Windows Bash 4+ |
| PowerShell 5.1+ | `bindings/powershell/Factory` | Module in the downloads; needs `factory` |
| Swift, Objective-C | XCFramework in the downloads | `import Factory` |

These packages are not in the registries of their languages. The ones that need `factory` start it as a process. They find it on the `PATH`, or through the variable `FACTORY`.

## A program and its host

```factory
record Line {
    sku: Text,
    count: Int,
}

// Price of one item in cents. The host knows it.
foreign fn price(host: Host, sku: Text) -> Result<Int, Text>;

fn total(host: Host, lines: List<Line>) -> Result<Int, Text> {
    var sum: Int = 0;
    for line in lines {
        let one: Int = try price(host, line.sku);
        set sum = sum + one * line.count;
    }
    return Ok(sum);
}
```

Python:

```python
import factory_lang

shop = factory_lang.load("shop.fact")
shop.host["price"] = lambda sku: 25
shop.call("total", lines=[{"sku": "bolt", "count": 4}])   # {'Ok': 100}
```

C++:

```cpp
factory::Program shop("shop.fact");
shop.host([](std::string_view name, std::string_view arguments) { return "25"; });
std::string answer = shop.call("total", R"({"lines": [{"sku": "bolt", "count": 4}]})");   // {"Ok":100}
```

Java:

```java
try (Program shop = Program.load("shop.fact")) {
    shop.setHost((name, arguments) -> "25");
    String answer = shop.call("total", "{\"lines\": [{\"sku\": \"bolt\", \"count\": 4}]}");
}
```

Go:

```go
shop, err := factory.Load("shop.fact")
shop.Host = map[string]factory.HostFunc{"price": func(arguments json.RawMessage) (any, error) { return 25, nil }}
var total factory.Result[int]
err = shop.Call("total", map[string]any{"lines": lines}, nil, &total)
```

Rust:

```rust
let mut shop = factory_lang::Program::load("shop.fact")?;
shop.set_host(|name, arguments| Ok("25".to_string()));
let answer = shop.call("total", r#"{"lines": []}"#, "{}")?;
```

Perl:

```perl
my $shop = Factory::Lang->load('shop.fact');
$shop->host(price => sub { my ($arguments) = @_; return 25 });
my $answer = $shop->call('total', { lines => [{ sku => 'bolt', count => 4 }] });
```

TypeScript:

```ts
import { Program, type Result } from "factory-lang";

const shop = await Program.load("shop.fact", { host: { price: () => 25 } });
const total = await shop.call<Result<number>>("total", { lines: [{ sku: "bolt", count: 4 }] });
await shop.close();
```

PHP:

```php
$shop = new VernAllWorks\Factory\Program('shop.fact', ['price' => fn(array $a) => 25]);
$total = $shop->call('total', ['lines' => [['sku' => 'bolt', 'count' => 4]]]);
```

Bash:

```bash
. factory.sh
factory_host_price() { echo 25; }
factory_start shop.fact
factory_run total '{"lines": [{"sku": "bolt", "count": 4}]}' && echo "$FACTORY_RESULT"
factory_stop
```

PowerShell:

```powershell
Import-Module ./Factory
$shop = Start-FactoryProgram shop.fact -HostFunction @{ price = { param($a) 25 } }
Invoke-FactoryFunction $shop total @{ lines = @(@{ sku = 'bolt'; count = 4 }) }
Stop-FactoryProgram $shop
```

C:

```c
factory_program *p = factory_load_file("shop.fact");
factory_set_host(p, callback, context);
char *answer = factory_call(p, "total", "{\"lines\": []}", NULL);
factory_free(answer);
factory_unload(p);
```

## Authority

A call gets no authority but `Console`, whose output is part of the answer. The rest is granted with options, for that call only:

| Option | Meaning |
| --- | --- |
| `allow_read`, `allow_write` | A folder |
| `allow_env`, `allow_net`, `allow_run` | Lists of names |
| `allow_clock`, `allow_random` | `true` |
| `max_steps`, `max_memory`, `max_time` | Limits: steps, megabytes, milliseconds |
| `seed` | Makes `random.int` repeatable |
| `input` | Text for `console.read_line` |
| `record`, `replay` | The path of a journal to write, or to answer effects from |

`Host` is granted by providing functions.

## Any other language

`factory call FILE FUNCTION ARGUMENTS OPTIONS` makes one call and prints the answer. For many calls, or to provide functions, start `factory serve FILE`. Each message is one line, with tabs between its fields:

| From `factory` | To `factory` |
| --- | --- |
| `ready` SCHEMA, or `failed` DIAGNOSTICS and the end | |
| | `call` FUNCTION ARGUMENTS OPTIONS |
| `foreign` FUNCTION ARGUMENTS | |
| | `ok` RESULT, or `error` MESSAGE |
| `result` RESULT ANSWER, or `fault` KIND MESSAGE ANSWER | |

Everything but the names and KIND is JSON. Write JSON without line breaks and tabs, which inside strings are escaped anyway. Send one call at a time.

## Rules for foreign functions

- `foreign fn` takes a `Host` and values with a JSON form. It returns `Result<T, Text>`, because a host can always fail. An exception in the host is an `Err`.
- It can have `requires` and `ensures`, which are checked at every call. `factory prove` does not take its `ensures` as proved.
- An answer that is not a `T` becomes an `Err` that says what is wrong with it.
- Calls are recorded in the journal, so a recorded call can be replayed without its host.
- Functions of the host run on the thread that made the call, one at a time, also when parallel tasks ask for them.

A Factory program cannot load a library or start foreign code by itself. Only its host can offer functions, and the signature of everything that uses them says `Host`.

## Good to know

- With the library, a program can be called from several threads at once. With `factory serve`, calls take turns.
- Every change is tested with all of these languages on Linux, macOS and Windows, with C and Swift in an iOS simulator, and with C and Java in an Android emulator.
- C, C++, Java, Rust, Swift and Bash pass JSON text; the other interfaces turn values into JSON and back. JSON text is for use with any JSON library.
- On Android and iOS there is no HTTP and no `process.run`. Offer a foreign function that uses the HTTP client of the app.
- If memory runs out, the process ends, as with most C libraries. `max_memory` limits a call well before that.
