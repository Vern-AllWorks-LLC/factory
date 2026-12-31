# The Factory language

This is a complete description of Factory 0.5. Files end in `.fact` and are UTF-8.

## A file

A file is a list of imports followed by declarations in any order. Comments start with `//`. The formatter moves a comment at the end of a line to the line above.

```factory
// A port number.
type Port = Int where value >= 1 && value <= 65535;

record Server {
    host: Text,
    port: Port,
    note: Option<Text>,
}

enum State {
    Idle,
    Busy(since: Int, server: Server),
}

const retries: Int = 3;

fn label(state: State) -> Text {
    match state {
        State.Idle => { return "idle"; }
        State.Busy(since, _) => { return "busy since " ++ int.to_text(since); }
    }
}

test "labels" {
    let server: Server = Server(host: "a", port: Port(80), note: None);
    expect label(State.Busy(since: retries, server: server)) == "busy since 3";
}
```

Types and variants are `UpperCamelCase`. Everything else is `lower_snake_case`. A name is declared once: shadowing is an error.

## Types

| Type | Values |
| --- | --- |
| `Int` | 64-bit signed. Overflow and division by zero are faults. `/` rounds toward zero. |
| `Float` | 64-bit, always finite. Literals need a decimal point. Use `float.add` and the like; operators are for `Int`. |
| `Bytes` | Any bytes. No literal: use `bytes.from_text`, `bytes.from_list` or `bytes.from_base64`. JSON holds them as base64. |
| `Bool`, `Text`, `Unit` | `true` `false`, Unicode text, `unit` |
| `List<T>`, `Map<K, V>` | `[1, 2]`, `map.empty()`. Map keys are `Int` or `Text`, and iterate in order. |
| `Option<T>`, `Result<T, E>` | `Some(x)` `None`, `Ok(x)` `Err(e)` |
| `record` | Built with every field named: `Server(host: "a", ...)`. Read with `server.host`. |
| `enum` | `State.Idle`, `State.Busy(since: 1, server: s)`. Read with `match`. |
| `type T = Base where condition` | `T(x)` faults if the condition is false. `T.from(x)` gives `Option<T>`. `t.value` is the base value. |

All values are immutable. There are no implicit conversions and no null.

## Functions and contracts

```factory
fn divide(a: Int, b: Int) -> Int
    requires b != 0
    requires a > -9223372036854775808
    ensures result * b + a % b == a
{
    return a / b;
}
```

Arguments are positional. Every parameter and result type is written. A function that returns nothing returns `Unit` and needs no `return`. Functions are not values.

`requires` must hold on entry and `ensures` on return, where `result` is the returned value. Both are checked on every call, and a broken one is a fault. A call whose arguments are all literals is checked by `factory check`.

## Generics

Functions, records, enums and `where` types can have up to four type parameters.

```factory
record Pair<A, B> {
    first: A,
    second: B,
}

type NonEmpty<T> = List<T> where list.length(value) > 0;

fn head<T>(xs: NonEmpty<T>) -> T {
    return list.at(xs.value, 0);
}

fn swap<A, B>(p: Pair<A, B>) -> Pair<B, A> {
    return Pair(first: p.second, second: p.first);
}

test "pairs" {
    let p: Pair<Text, Int> = swap(Pair(first: 1, second: "a"));
    expect p.first == "a" && head(NonEmpty([4, 5])) == 4;
}
```

Type arguments are written in types and never in calls, where they follow from the arguments and the expected type. A generic is checked once, for every type it could be used with: inside it, a `T` can be stored, passed and compared with `==`, but not converted to JSON. A type parameter cannot stand for a capability.

## Statements

| Form | Notes |
| --- | --- |
| `let x: T = e;` | Cannot change. The type is required. `let _: T = e;` discards a value. |
| `var x: T = e;` then `set x = e;` | The only mutation. It is local to the function. |
| `if c { } else if d { } else { }` | A statement, not an expression |
| `while c { }`, `for x in list { }` | `break;` and `continue;` work in both. `for i in int.range(0, n)` builds no list. |
| `while c invariant i { }` | `invariant` clauses follow the condition of `while` or `for`. They must hold before every round and when the loop ends by itself. They let `factory prove` reason about the loop. |
| `while c invariant i decreases m { }` | `decreases` gives up to three `Int` measures that show why the loop ends. See [Proofs](#proofs). |
| `parallel { let a: A = f(x); let b: B = g(y); }` | Run the calls at the same time. The names are available after the block. |
| `let ys: List<B> = parallel f(x) for x in xs;` | Run the call for every item at the same time. The results keep the order of the list. |
| `match e { Some(x) => { } None => { } }` | `Option`, `Result` and enums. One arm per variant and no catch-all. `_` ignores a field. |
| `match n { 0 => { } -1 => { } _ => { } }` | `Text` and `Int`. Here a last `_` for everything else is required. |
| `let x: T = match e { Some(n) => n, None => 0 };` | `match` and `if` give a value right after `return` or the `=` of `let`, `var` and `set`. See below. |
| `return e;` | |
| `expect c;` | A fault if `c` is false |
| `f(x);` | Only for calls that return `Unit` |
| `let x: T = try e;` | If `e` is `Err`, return it from this function; otherwise unwrap `Ok`. Also works with `var`, `set`, or as a statement. |

A branch that gives a value is an expression, or a block that leaves with `return`, `break` or `continue`. It may use `try`. An `if` that gives a value needs an `else`:

```factory
fn price(kind: Text, count: Int, discount: Option<Int>) -> Result<Int, Text> {
    let one: Int = match kind {
        "tea" => 250,
        "coffee" => 320,
        _ => { return Err("no " ++ kind); }
    };
    let off: Int = match discount { Some(percent) => percent, None => 0 };
    let total: Int = one * count;
    return if off > 0 && off <= 100 { Ok(total - total * off / 100) } else { Ok(total) };
}
```

## Parallel tasks

```factory
fn load(files: FileRead, name: Text) -> Result<Text, Text> {
    return file.read(files, name);
}

fn total_length(files: FileRead, names: List<Text>) -> Int {
    let texts: List<Result<Text, Text>> = parallel load(files, name) for name in names;
    var total: Int = 0;
    for t in texts { set total = total + text.length(result.or(t, "")); }
    return total;
}
```

A task is one function call. Its arguments are evaluated before any task starts. Tasks share nothing they could change, and all of them end before the statement does. At most 8 tasks of a statement run at once.

The outcome does not depend on scheduling. Console output appears in the order of the tasks. If tasks fault, the first by position is reported and the later ones are cancelled. With `--seed`, each task has its own random numbers. What tasks do to the same file is up to you.

A statement can have a deadline in milliseconds. Its results are then options, and `None` is a task that was too late:

```factory
fn sizes(files: FileRead, clock: Clock, names: List<Text>) -> List<Option<Int>> {
    let found: List<Option<Int>> = parallel within(clock, 2000) size(files, name) for name in names;
    parallel within(clock, 500) {
        let first: Option<Int> = size(files, "first.txt");
    }
    return list.push(found, first);
}

fn size(files: FileRead, name: Text) -> Int {
    return text.length(result.or(file.read(files, name), ""));
}
```

A task that is too late is stopped, and its console output is dropped. What it did to the outside world before that is not undone. A replay takes the late tasks from the journal, not from the clock.

## Expressions

From loosest to tightest:

1. `&&` and `||`, which need parentheses when mixed
2. `==` and `!=` on any type, and `<` `<=` `>` `>=` on `Int`; they do not chain
3. `+` `-` on `Int`, and `++` on `Text`
4. `*` `/` `%` on `Int`
5. `-x` `!x`
6. `x.field`

Text escapes are `\n` `\t` `\r` `\"` `\\` and `\u{1F600}`. There is no index operator: `list.at(xs, i)` faults when out of range, and `list.get(xs, i)` returns an `Option`. Values have no methods. Functions of the standard library are always written with their namespace, as in `text.length(t)`. Run `factory builtins` for the list.

## Habits from other languages

These are the mistakes that are made most, and what to write instead:

| Not | But |
| --- | --- |
| `'text'` | `"text"` |
| `let mut x = 1;` | `var x: Int = 1;` |
| `match r { Ok(_) => true, Err(_) => false }` as the last line | `return match r { Ok(_) => true, Err(_) => false };` |
| `1 + match o { ... }` | `let n: Int = match o { ... };`, then `1 + n` |
| `Some(_) => return 1,` | `Some(_) => { return 1; }` |
| `r.is_ok()`, `xs.len()` | `result.is_ok(r)`, `list.length(xs)` |
| `result.value` of an `Option` | `match`, or `option.or(result, 0)` inside a condition |
| `a ==> b` in a condition | `!(a) \|\| (b)` |
| `import json from "std/json.fact";` | Nothing: the standard library is always there |
| `forall i: ...` in a condition | A call of a function that goes through the list and returns a `Bool` |

Reserved words cannot be names of variables, parameters or functions: `import const record enum fn requires ensures let var if else while for in match return expect break continue try parallel invariant hole true false unit`.

## Holes

`hole` or `hole "what goes here"` stands for code not yet written. It has whatever type its place needs. `factory check` reports that type and every name in scope. Running it is a fault.

## Effects

The outside world is reached only through capabilities. They are parameters of `main`, granted on the command line, and passed on explicitly.

| Capability | Grant | Functions |
| --- | --- | --- |
| `Console` | always | `console.print`, `console.error`, `console.read_line` |
| `FileRead` | `--allow-read=DIR` | `file.read`, `file.read_bytes`, `file.list` |
| `FileWrite` | `--allow-write=DIR` | `file.write`, `file.write_bytes`, `file.append`, `file.remove` |
| `Env` | `--allow-env=NAME,...` | `env.get` |
| `Clock` | `--allow-clock` | `clock.now_ms`, `clock.sleep_ms` |
| `Random` | `--allow-random` | `random.int` |
| `Process` | `--allow-run=PROGRAM,...` | `process.run` |
| `Net` | `--allow-net=HOST,...` | `net.request`, `net.stream`, `net.upload` |
| `Host` | by a host program | functions declared with `foreign fn` |

```factory
fn main(args: List<Text>, console: Console, files: FileRead) -> Int {
    let logs: FileRead = file.narrow_read(files, "logs");
    match newest(logs) {
        Ok(name) => {
            console.print(console, name);
            return 0;
        }
        Err(problem) => {
            console.error(console, problem ++ " " ++ text.join(args, " "));
            return 1;
        }
    }
}

fn newest(logs: FileRead) -> Result<Text, Text> {
    let names: List<Text> = try file.list(logs, ".");
    return Ok(option.or(list.get(list.reverse(names), 0), "none"));
}
```

`main` takes an optional `args: List<Text>`, then capabilities, and returns an exit status from 0 to 255. A capability can be a parameter or a `let`. It cannot be stored in another value, returned, or used in a contract, a constant or a test. Paths are relative to the granted folder, may not contain `.` or `..` parts, and do not follow symbolic links.

`net.request` takes an `HttpRequest` and returns an `HttpResponse`, both built-in records:

```factory
fn ask(net: Net, question: Text) -> Result<Text, Text> {
    let request: HttpRequest = HttpRequest(
        method: "POST",
        url: "https://api.example.com/ask",
        headers: map.set(map.empty(), "content-type", "text/plain"),
        body: bytes.from_text(question),
        timeout_ms: 5000,
    );
    let reply: HttpResponse = try net.request(net, request);
    if reply.status != 200 { return Err("status " ++ int.to_text(reply.status)); }
    return Ok(option.or(bytes.to_text(reply.body), "not text"));
}
```

A grant names a host exactly, with the port if it is not 80 for `http` or 443 for `https`: `--allow-net=api.example.com,localhost:8080`. Certificates are always verified. Redirects are returned, not followed. Response header names are in lower case. A status such as 404 is an `Ok`; an `Err` means that no response arrived.

`net.stream` takes the same request and gives the response as it arrives. In a `for` loop each event is delivered when it happens, and leaving the loop ends the exchange:

```factory
fn follow(net: Net, console: Console, request: HttpRequest) -> Int {
    var size: Int = 0;
    for event in net.stream(net, request) {
        match event {
            HttpEvent.Started(status, _) => {
                console.print(console, "status " ++ int.to_text(status));
            }
            HttpEvent.Data(data) => {
                set size = size + bytes.length(data);
                if size > 1000000 { break; }
            }
            HttpEvent.Finished => { console.print(console, "done"); }
            HttpEvent.Failed(problem) => { console.error(console, problem); }
        }
    }
    return size;
}
```

`net.upload(net, files, request, path)` sends a file as the body, piece by piece, so its size does not matter. The body of the request must be empty.

The last event is `Finished` or `Failed`. A character can be split between two `Data` events, so join bytes before turning them into text. `timeout_ms` covers the whole exchange.

A program that is embedded in another can use functions of its host. They are declared without a body, take a `Host` and return a `Result` with `Text` errors:

```factory
foreign fn price(host: Host, sku: Text) -> Result<Int, Text>
    requires text.length(sku) > 0;
```

See [EMBEDDING.md](EMBEDDING.md).

Ordinary failures, such as a missing file, are `Err` values. Reaching outside the grant is a fault.

## Faults

A fault ends the run. A program cannot catch it. It has a kind, a location, the arguments of the calls in progress and, for a broken contract, the contract. The kinds are:

`overflow` `divide_by_zero` `float_range` `index_out_of_range` `invalid_argument` `requires_failed` `ensures_failed` `refinement_failed` `invariant_failed` `decreases_failed` `expect_failed` `hole_reached` `permission_denied` `invalid_input` `step_limit` `memory_limit` `time_limit` `call_depth` `output_limit` `replay_diverged` `journal_failed` `internal`

## Tests

```factory
fn clamp(n: Int, low: Int, high: Int) -> Int
    requires low <= high
    ensures result >= low && result <= high
{
    return int.max(low, int.min(n, high));
}

test "keeps values in range" {
    expect clamp(5, 0, 3) == 3;
}

test "is stable" (n: Int, low: Int, high: Int)
    requires low <= high
{
    let once: Int = clamp(n, low, high);
    expect clamp(once, low, high) == once;
}
```

A test with parameters is a property, run on generated inputs that satisfy its `requires`. `factory test` also generates inputs for every function that has an `ensures` and takes no capability. Inputs include the extremes of `Int`, so arithmetic that can overflow will be caught doing so: narrow the inputs with `requires` or a `where` type. A result is `inconclusive`, and the command fails, when no generated input satisfied the conditions. Runs are repeatable, and `--seed N` changes the inputs.

A generic function is tested with `Int` for every type parameter.

## Proofs

`factory prove FILE` tries to show that functions and tests finish, and meet every condition, for every input: postconditions, `expect`, the preconditions of the functions they call, `where` types, invariants, and the absence of overflow, division by zero and bad indexes. It answers `proved` or `unknown`, and lists the conditions it could not settle. A function is proved only if everything it calls is, in any module. `unknown` does not mean wrong: `factory test` looks for actual counterexamples.

It is good at arithmetic with `+`, `-`, comparisons and constants, at lengths of lists and text, and at variants. It knows little about the contents of lists, maps and text, products of variables, `Float`, and results from outside. To help it, bound inputs with `requires` or `where` types, state `ensures` on helper functions, and give loops an `invariant`: after a loop, only its invariants and its ended condition are known about the variables it changes.

Of a function that is called, only its `ensures` is known, not its body, so a condition such as `ensures is_fine(result)` cannot be proved. Write the condition itself. For an `Option`, that is `ensures option.or(result, 0) >= 0`.

To finish, a `while` loop or a recursive function needs a measure: integers that never go below zero and get smaller each time. Often it is found without help: a parameter, the length of a list, the gap between two numbers, or a part of an enum or record passed on in place of the whole. When it is not, write it after the contracts or invariants. Functions that call each other all need one:

```factory
fn is_even(n: Int) -> Bool
    requires n >= 0
    decreases n
{
    if n == 0 { return true; }
    return is_odd(n - 1);
}

fn is_odd(n: Int) -> Bool
    requires n >= 0
    decreases n
{
    if n == 0 { return false; }
    return is_even(n - 1);
}
```

With several measures, as in `decreases a, b`, a later one may grow when an earlier one gets smaller. A written measure is also checked when code runs.

## Security scan

Checking a program also looks for common vulnerabilities. A finding is a warning with the category `security` and a CWE number:

| Code | Found |
| --- | --- |
| `SQL_INJECTION` | Text from elsewhere in an SQL statement |
| `HTML_INJECTION` | Text from elsewhere in HTML, without `html.escape` |
| `URL_INJECTION` | Text from elsewhere in a URL, without `url.encode` |
| `COMMAND_INJECTION` | Text from elsewhere in code for a shell or interpreter |
| `HARDCODED_SECRET` | Passwords, tokens and keys in the code |
| `SECRET_EXPOSED`, `SECRET_IN_URL` | Secrets that are printed, or sent as part of a URL |
| `INSECURE_URL` | `http://` to another machine |
| `WEAK_PASSWORD_HASH` | A password hashed with SHA-256 |

The scan follows values within a function, and recognizes secrets by their form or name. It misses some flaws and can be wrong about others. To accept a finding, give the reason in a comment above the statement or declaration:

```factory
fn cell(content: Text) -> Text {
    // allow HTML_INJECTION: the caller passes HTML
    return "<td>" ++ content ++ "</td>";
}
```

With `FACTORY_SECURITY=advanced`, `check`, `fix` and `build` also ask cve.org about the software that the program uses:

- for `net`, libcurl and the libraries it is built with, if they are separate from the system
- programs named in `process.run`, if Factory knows how cve.org calls them; the others are listed as `not_checked`
- the C library on Linux, for `build`

Versions are those of the machine that runs the scan. A match is a `KNOWN_VULNERABILITY` that names the version to update to, if the records have one. Many systems repair a package without changing its version, so check with yours before acting. Factory cannot update system software: `factory fix` applies the repairs suggested for the code. For flaws in the code, `check --json` lists CVEs of the same kind that were exploited in other software.

Only the names of the software and CWE numbers are sent to cve.org. Answers are kept for a day, in the user's cache folder. If cve.org cannot be reached, `SCAN_INCOMPLETE` says so.

## Patterns and dates

`regex.matches`, `regex.find`, `regex.find_all` and `regex.replace` take a regular expression first. A match is a list: the whole match, then the text of each group.

```factory
fn swap(name: Text) -> Text {
    return regex.replace("^(\\w+) (\\w+)$", name, "$2, $1");
}

fn numbers(t: Text) -> List<Int> {
    var out: List<Int> = [];
    for m in regex.find_all("-?\\d+", t) {
        set out = list.push(out, option.or(int.parse(list.at(m, 0)), 0));
    }
    return out;
}
```

Patterns have groups, `(?:...)`, `|`, `*` `+` `?` `{2,5}` and their lazy forms with `?`, `[a-z]`, `[^a-z]`, `.` for all but a line break, `^` and `$` for the ends of the text, `\\d` `\\w` `\\s` for ASCII and `\\D` `\\W` `\\S`, `\\b` `\\B`, and `(?i)` at the start to ignore the case of ASCII letters. There is no lookaround and no reference to a group in a pattern. In return, the time to match only grows with the length of the text, whatever the pattern. A pattern written in the code is checked with the program.

A point in time is an `Int`, in milliseconds since 1970, as `clock.now_ms` gives it. `date.format` and `date.parse` convert it from and to ISO 8601, `date.parts` and `date.from_parts` to a `DateParts` record with `year`, `month`, `day`, `hour`, `minute`, `second` and `millisecond`, all in UTC. A day has 86400000 milliseconds.

## JSON

`json.encode(value)` and `json.decode(text)` convert any type without capabilities. The expected type drives decoding, which rejects unknown, missing and repeated fields and values that break a `where` condition. The error names the JSON path.

| Factory | JSON |
| --- | --- |
| record | object; an `Option` field may be absent |
| variant without fields, with fields | `"Idle"`, `{"Busy": {"since": 1}}` |
| `None`, `Some(x)` | `null`, `x` |
| `Ok(x)`, `Err(e)` | `{"Ok": x}`, `{"Err": e}` |
| `Map` | object |

Answers of web services often have more fields than you need. `json.field(t, name)` gives the JSON of one field and `json.items(t)` that of each item of an array, to be decoded or taken apart further:

```factory
fn first_name(answer: Text) -> Result<Text, Text> {
    let results: Text = try json.field(answer, "results");
    let items: List<Text> = try json.items(results);
    let name: Text = try json.field(option.or(list.get(items, 0), "{}"), "name");
    return json.decode(name);
}
```

`Bytes` are a base64 string. An `Option` of an `Option` or of `Unit` has no JSON form. Nesting is limited to 200 levels when decoding.

## Imports

`import orders from "lib/orders.fact";` gives access to `orders.total(x)`, `orders.Order` and `orders.Status.Open`. Paths are relative to the importing file and cannot contain `..`. Everything in a module is public. To pin a file, add its hash, which `factory hash` prints as `file_hash`: `import orders from "lib/orders.fact" hash "sha256:...";`

### Packages

A Factory file that someone shares at an https address can be added to a project, with all files that it imports beside or below it:

```
$ factory add https://example.com/shop/v1/money.fact
{"ok":true,"written":false,"state":"new","import":"import money from \"packages/money/money.fact\" hash \"sha256:...\";", ... "may_ask_for":["FileRead"], ...}
$ factory add https://example.com/shop/v1/money.fact --write
```

Without `--write` it only tells what it found: the functions, the authority that they ask for, and what the security scan says. With it, the files are copied to `packages/`, to be kept with your own. The answer has the `import` line, with the hash. Nothing of a package runs when it is added, and no build fetches anything. Use an address that names a version, such as a tag. Running the command again tells whether the files there have changed.

## Projects

The project is every `.fact` file below the folder that `factory` is started in, but for hidden folders, `packages`, `node_modules`, `target`, `build`, `dist` and `vendor`.

- `factory check .`, `test`, `prove`, `fmt --write` and `fix --write` work on all files of a folder.
- `factory rename FILE OLD NEW` renames a declaration and its uses in all files.
- `factory query FILE refs NAME` and `impact NAME` look in all files.
- `factory edit` changes one node, and refuses if a file that imports this one would have new errors.
- `factory edit --batch EDITS` makes several changes at once, in one or more files. Either all are made or none:

```json
[
  {"file": "money.fact", "node": "add", "with": "fn add(xs: List<Int>) -> Int { ... }"},
  {"file": "shop.fact", "node": "total.body.0", "with": "return money.add(prices);"},
  {"file": "new.fact", "source": "fn one() -> Int { return 1; }"}
]
```

Each has a `file` and `source`, the whole text of a new or existing file, or a `node` with one of `with`, `before`, `after` and `"delete": true`. `expect_hash` refuses if the node has changed. They are applied in order. Nothing is written without `--write`.

## Node ids

Tools name code by its path in the syntax tree: `sort.body.1.body.0.value` is the value of the first statement in the body of the second statement of `sort`. `factory ast FILE` lists every node with its type. Diagnostics and faults carry the id, `factory query FILE node ID` shows a node and its hash, and `factory edit` replaces, deletes or inserts next to one. With `--expect-hash`, an edit is refused if the node has changed. An edit changes the file only if the result has no errors, or fewer than before.
