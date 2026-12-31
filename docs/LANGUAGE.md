# The Factory language

This is a complete description of Factory 0.1. Files end in `.fact` and are UTF-8.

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
        State.Idle => {
            return "idle";
        }
        State.Busy(since, _) => {
            return "busy since " ++ int.to_text(since);
        }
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
| `Bool`, `Text`, `Unit` | `true` `false`, Unicode text, `unit` |
| `List<T>`, `Map<K, V>` | `[1, 2]`, `map.empty()`. Map keys are `Int` or `Text`, and iterate in order. |
| `Option<T>`, `Result<T, E>` | `Some(x)` `None`, `Ok(x)` `Err(e)` |
| `record` | Built with every field named: `Server(host: "a", ...)`. Read with `server.host`. |
| `enum` | `State.Idle`, `State.Busy(since: 1, server: s)`. Read with `match`. |
| `type T = Base where condition` | `T(x)` faults if the condition is false. `T.from(x)` gives `Option<T>`. `t.value` is the base value. |

All values are immutable. There are no implicit conversions, no null and no user-defined generics.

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

## Statements

| Form | Notes |
| --- | --- |
| `let x: T = e;` | Cannot change. The type is required. `let _: T = e;` discards a value. |
| `var x: T = e;` then `set x = e;` | The only mutation. It is local to the function. |
| `if c { } else if d { } else { }` | A statement, not an expression |
| `while c { }`, `for x in list { }` | `break;` and `continue;` work in both. `for i in int.range(0, n)` builds no list. |
| `match e { Some(x) => { } None => { } }` | `Option`, `Result` and enums. One arm per variant and no catch-all. `_` ignores a field. |
| `return e;` | |
| `expect c;` | A fault if `c` is false |
| `f(x);` | Only for calls that return `Unit` |
| `let x: T = try e;` | If `e` is `Err`, return it from this function; otherwise unwrap `Ok`. Also works with `var`, `set`, or as a statement. |

## Expressions

From loosest to tightest:

1. `&&` and `||`, which need parentheses when mixed
2. `==` and `!=` on any type, and `<` `<=` `>` `>=` on `Int`; they do not chain
3. `+` `-` on `Int`, and `++` on `Text`
4. `*` `/` `%` on `Int`
5. `-x` `!x`
6. `x.field`

Text escapes are `\n` `\t` `\r` `\"` `\\` and `\u{1F600}`. There is no index operator: `list.at(xs, i)` faults when out of range, and `list.get(xs, i)` returns an `Option`. Values have no methods. Functions of the standard library are always written with their namespace, as in `text.length(t)`. Run `factory builtins` for the list.

## Holes

`hole` or `hole "what goes here"` stands for code not yet written. It has whatever type its place needs. `factory check` reports that type and every name in scope. Running it is a fault.

## Effects

The outside world is reached only through capabilities. They are parameters of `main`, granted on the command line, and passed on explicitly.

| Capability | Grant | Functions |
| --- | --- | --- |
| `Console` | always | `console.print`, `console.error`, `console.read_line` |
| `FileRead` | `--allow-read=DIR` | `file.read`, `file.list` |
| `FileWrite` | `--allow-write=DIR` | `file.write`, `file.remove` |
| `Env` | `--allow-env=NAME,...` | `env.get` |
| `Clock` | `--allow-clock` | `clock.now_ms`, `clock.sleep_ms` |
| `Random` | `--allow-random` | `random.int` |
| `Process` | `--allow-run=PROGRAM,...` | `process.run` |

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

Ordinary failures, such as a missing file, are `Err` values. Reaching outside the grant is a fault.

## Faults

A fault ends the run. A program cannot catch it. It has a kind, a location, the arguments of the calls in progress and, for a broken contract, the contract. The kinds are:

`overflow` `divide_by_zero` `float_range` `index_out_of_range` `invalid_argument` `requires_failed` `ensures_failed` `refinement_failed` `expect_failed` `hole_reached` `permission_denied` `invalid_input` `step_limit` `memory_limit` `call_depth` `output_limit` `replay_diverged` `journal_failed` `internal`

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

## JSON

`json.encode(value)` and `json.decode(text)` convert any type without capabilities. The expected type drives decoding, which rejects unknown, missing and repeated fields and values that break a `where` condition. The error names the JSON path.

| Factory | JSON |
| --- | --- |
| record | object; an `Option` field may be absent |
| variant without fields, with fields | `"Idle"`, `{"Busy": {"since": 1}}` |
| `None`, `Some(x)` | `null`, `x` |
| `Ok(x)`, `Err(e)` | `{"Ok": x}`, `{"Err": e}` |
| `Map` | object |

An `Option` of an `Option` or of `Unit` has no JSON form. Nesting is limited to 200 levels when decoding.

## Imports

`import orders from "lib/orders.fact";` gives access to `orders.total(x)`, `orders.Order` and `orders.Status.Open`. Paths are relative to the importing file and cannot contain `..`. Everything in a module is public. To pin a file, add its hash, which `factory hash` prints as `file_hash`: `import orders from "lib/orders.fact" hash "sha256:...";`

## Node ids

Tools name code by its path in the syntax tree: `sort.body.1.body.0.value` is the value of the first statement in the body of the second statement of `sort`. `factory ast FILE` lists every node with its type. Diagnostics and faults carry the id, `factory query FILE node ID` shows a node and its hash, and `factory edit` replaces, deletes or inserts next to one. With `--expect-hash`, an edit is refused if the node has changed. An edit changes the file only if the result has no errors, or fewer than before.
