/* Factory: builtin functions. Each line gives an identifier, the signature in
 * Factory syntax (the checker parses it) and a one-line description.
 * EFFECT builtins act on the outside world, and are recorded and replayed.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */
#ifndef FACTORY_BUILTINS_H
#define FACTORY_BUILTINS_H

#include "ast.h"

#define BUILTINS(PURE, EFFECT)                                                                     \
    PURE(INT_TO_TEXT, "int.to_text(n: Int) -> Text", "Decimal text.")                              \
    PURE(INT_PARSE, "int.parse(t: Text) -> Option<Int>", "Decimal digits with an optional leading minus; None otherwise.") \
    PURE(INT_TO_FLOAT, "int.to_float(n: Int) -> Float", "Nearest Float.")                          \
    PURE(INT_RANGE, "int.range(from: Int, to: Int) -> List<Int>", "from, from + 1, ... up to but not including to. Free in a for loop.") \
    PURE(INT_MIN, "int.min(a: Int, b: Int) -> Int", "The smaller value.")                          \
    PURE(INT_MAX, "int.max(a: Int, b: Int) -> Int", "The larger value.")                           \
    PURE(INT_ABS, "int.abs(n: Int) -> Int", "Absolute value; faults on the least Int.")            \
    PURE(FLOAT_ADD, "float.add(a: Float, b: Float) -> Float", "Sum. Any Float result that is not finite is a fault.") \
    PURE(FLOAT_SUB, "float.sub(a: Float, b: Float) -> Float", "Difference.")                       \
    PURE(FLOAT_MUL, "float.mul(a: Float, b: Float) -> Float", "Product.")                          \
    PURE(FLOAT_DIV, "float.div(a: Float, b: Float) -> Float", "Quotient; faults when b is zero.")  \
    PURE(FLOAT_SQRT, "float.sqrt(a: Float) -> Float", "Square root; faults when a is negative.")   \
    PURE(FLOAT_FLOOR, "float.floor(a: Float) -> Float", "Largest whole Float that is not greater.") \
    PURE(FLOAT_LESS, "float.less(a: Float, b: Float) -> Bool", "a < b.")                           \
    PURE(FLOAT_TO_INT, "float.to_int(a: Float) -> Option<Int>", "Truncate toward zero; None if out of range.") \
    PURE(FLOAT_TO_TEXT, "float.to_text(a: Float) -> Text", "Shortest text that parses back to the same value.") \
    PURE(FLOAT_FORMAT, "float.format(a: Float, decimals: Int) -> Text", "Rounded to 0 to 20 decimals, without an exponent.") \
    PURE(FLOAT_PARSE, "float.parse(t: Text) -> Option<Float>", "Parse 1.5, -2 or 1.0e9.")          \
    PURE(BOOL_TO_TEXT, "bool.to_text(b: Bool) -> Text", "true or false.")                          \
    PURE(TEXT_LENGTH, "text.length(t: Text) -> Int", "Number of code points.")                     \
    PURE(TEXT_SLICE, "text.slice(t: Text, from: Int, to: Int) -> Text", "Code points from..to; requires 0 <= from <= to <= length.") \
    PURE(TEXT_SPLIT, "text.split(t: Text, separator: Text) -> List<Text>", "Split at each separator, which must not be empty.") \
    PURE(TEXT_JOIN, "text.join(parts: List<Text>, separator: Text) -> Text", "Concatenate with a separator between parts.") \
    PURE(TEXT_CHARS, "text.chars(t: Text) -> List<Text>", "One Text per code point.")              \
    PURE(TEXT_INDEX_OF, "text.index_of(t: Text, part: Text) -> Option<Int>", "Code point index of the first occurrence.") \
    PURE(TEXT_CONTAINS, "text.contains(t: Text, part: Text) -> Bool", "Whether part occurs in t.") \
    PURE(TEXT_STARTS_WITH, "text.starts_with(t: Text, prefix: Text) -> Bool", "Prefix test.")      \
    PURE(TEXT_ENDS_WITH, "text.ends_with(t: Text, suffix: Text) -> Bool", "Suffix test.")          \
    PURE(TEXT_REPLACE, "text.replace(t: Text, old: Text, new: Text) -> Text", "Replace every occurrence; old must not be empty.") \
    PURE(TEXT_TRIM, "text.trim(t: Text) -> Text", "Remove spaces, tabs and line breaks at both ends.") \
    PURE(TEXT_LOWER, "text.lower(t: Text) -> Text", "Lower-case ASCII letters.")                   \
    PURE(TEXT_UPPER, "text.upper(t: Text) -> Text", "Upper-case ASCII letters.")                   \
    PURE(TEXT_COMPARE, "text.compare(a: Text, b: Text) -> Int", "-1, 0 or 1, by code point.")      \
    PURE(TEXT_CODE, "text.code(t: Text) -> Int", "First code point; t must not be empty.")         \
    PURE(TEXT_FROM_CODE, "text.from_code(code: Int) -> Option<Text>", "Text of one code point; None if invalid.") \
    PURE(URL_ENCODE, "url.encode(t: Text) -> Text", "Percent-encode everything but letters, digits and -._~ so that a text is one part of a URL.") \
    PURE(URL_DECODE, "url.decode(t: Text) -> Option<Text>", "Undo percent-encoding; None if malformed.") \
    PURE(HTML_ESCAPE, "html.escape(t: Text) -> Text", "Make a text safe inside HTML and quoted attributes.") \
    PURE(HTML_UNESCAPE, "html.unescape(t: Text) -> Text", "Turn named and numeric character references of basic HTML into characters.") \
    PURE(REGEX_MATCHES, "regex.matches(pattern: Text, t: Text) -> Bool", "Whether the pattern occurs in t; ^ and $ stand for its ends.") \
    PURE(REGEX_FIND, "regex.find(pattern: Text, t: Text) -> Option<List<Text>>", "The first match: its text, then that of each group, which is empty if the group took no part.") \
    PURE(REGEX_FIND_ALL, "regex.find_all(pattern: Text, t: Text) -> List<List<Text>>", "All matches that do not overlap, each as in regex.find.") \
    PURE(REGEX_REPLACE, "regex.replace(pattern: Text, t: Text, new: Text) -> Text", "Replace every match. In new, $1 to $9 are the groups, $0 is the match, and $$ is a dollar sign.") \
    PURE(DATE_FORMAT, "date.format(ms: Int) -> Text", "ISO 8601 in UTC, such as 2026-12-31T23:59:59Z; ms counts from 1970, as clock.now_ms does. Years 1 to 9999.") \
    PURE(DATE_PARSE, "date.parse(t: Text) -> Option<Int>", "Milliseconds of 2026-12-31 or 2026-12-31T23:59:59.123+01:00, in UTC if no zone is given.") \
    PURE(DATE_PARTS, "date.parts(ms: Int) -> DateParts", "Year, month, day and time in UTC. Years 1 to 9999.") \
    PURE(DATE_FROM_PARTS, "date.from_parts(parts: DateParts) -> Option<Int>", "Milliseconds of a date in UTC; None if there is no such date.") \
    PURE(DATE_WEEKDAY, "date.weekday(ms: Int) -> Int", "1 for Monday to 7 for Sunday, in UTC. Years 1 to 9999.") \
    PURE(TEXT_SHA256, "text.sha256(t: Text) -> Text", "SHA-256 of the UTF-8 bytes, in hex.")       \
    PURE(BYTES_FROM_TEXT, "bytes.from_text(t: Text) -> Bytes", "The UTF-8 bytes of a text.")       \
    PURE(BYTES_TO_TEXT, "bytes.to_text(b: Bytes) -> Option<Text>", "The text, or None if the bytes are not UTF-8.") \
    PURE(BYTES_FROM_LIST, "bytes.from_list(values: List<Int>) -> Bytes", "One byte per item; each must be 0 to 255.") \
    PURE(BYTES_FROM_BASE64, "bytes.from_base64(t: Text) -> Option<Bytes>", "Decode padded base64; None if malformed.") \
    PURE(BYTES_TO_BASE64, "bytes.to_base64(b: Bytes) -> Text", "Padded base64.")                   \
    PURE(BYTES_LENGTH, "bytes.length(b: Bytes) -> Int", "Number of bytes.")                        \
    PURE(BYTES_AT, "bytes.at(b: Bytes, index: Int) -> Int", "A byte, 0 to 255; requires 0 <= index < length.") \
    PURE(BYTES_SLICE, "bytes.slice(b: Bytes, from: Int, to: Int) -> Bytes", "Bytes from..to; requires 0 <= from <= to <= length.") \
    PURE(BYTES_CONCAT, "bytes.concat(a: Bytes, b: Bytes) -> Bytes", "a followed by b.")            \
    PURE(BYTES_INDEX_OF, "bytes.index_of(b: Bytes, part: Bytes) -> Option<Int>", "Index of the first occurrence.") \
    PURE(LIST_LENGTH, "list.length(xs: List<T>) -> Int", "Number of items.")                       \
    PURE(LIST_AT, "list.at(xs: List<T>, index: Int) -> T", "The item; requires 0 <= index < length.") \
    PURE(LIST_GET, "list.get(xs: List<T>, index: Int) -> Option<T>", "The item, or None when out of range.") \
    PURE(LIST_PUSH, "list.push(xs: List<T>, item: T) -> List<T>", "The list with item at the end.") \
    PURE(LIST_SET, "list.set(xs: List<T>, index: Int, item: T) -> List<T>", "The list with one item replaced; requires 0 <= index < length.") \
    PURE(LIST_SLICE, "list.slice(xs: List<T>, from: Int, to: Int) -> List<T>", "Items from..to; requires 0 <= from <= to <= length.") \
    PURE(LIST_CONCAT, "list.concat(a: List<T>, b: List<T>) -> List<T>", "a followed by b.")        \
    PURE(LIST_REVERSE, "list.reverse(xs: List<T>) -> List<T>", "Items in reverse order.")          \
    PURE(LIST_CONTAINS, "list.contains(xs: List<T>, item: T) -> Bool", "Whether an equal item occurs.") \
    PURE(LIST_SORT_INT, "list.sort_int(xs: List<Int>) -> List<Int>", "Ascending order.")           \
    PURE(LIST_SORT_TEXT, "list.sort_text(xs: List<Text>) -> List<Text>", "Ascending order, by code point.") \
    PURE(MAP_EMPTY, "map.empty() -> Map<K, V>", "A map with no entries.")                          \
    PURE(MAP_LENGTH, "map.length(m: Map<K, V>) -> Int", "Number of entries.")                      \
    PURE(MAP_GET, "map.get(m: Map<K, V>, key: K) -> Option<V>", "The value, or None.")             \
    PURE(MAP_HAS, "map.has(m: Map<K, V>, key: K) -> Bool", "Whether the key is present.")          \
    PURE(MAP_SET, "map.set(m: Map<K, V>, key: K, value: V) -> Map<K, V>", "The map with one entry added or replaced.") \
    PURE(MAP_REMOVE, "map.remove(m: Map<K, V>, key: K) -> Map<K, V>", "The map without the key.")  \
    PURE(MAP_KEYS, "map.keys(m: Map<K, V>) -> List<K>", "Keys in ascending order.")                \
    PURE(OPTION_OR, "option.or(o: Option<T>, fallback: T) -> T", "The value inside Some, or the fallback.") \
    PURE(RESULT_IS_OK, "result.is_ok(r: Result<T, E>) -> Bool", "Whether it is Ok.")                \
    PURE(RESULT_OR, "result.or(r: Result<T, E>, fallback: T) -> T", "The value inside Ok, or the fallback.") \
    PURE(JSON_ENCODE, "json.encode(value: T) -> Text", "Canonical JSON for any serializable type.") \
    PURE(JSON_DECODE, "json.decode(t: Text) -> Result<T, Text>", "Parse and validate JSON against the expected type.") \
    PURE(JSON_FIELD, "json.field(t: Text, name: Text) -> Result<Text, Text>", "The JSON of one field of an object, for JSON with more in it than you need.") \
    PURE(JSON_ITEMS, "json.items(t: Text) -> Result<List<Text>, Text>", "The JSON of each item of an array.") \
    PURE(FILE_NARROW_READ, "file.narrow_read(files: FileRead, folder: Text) -> FileRead", "A capability limited to a sub-folder.") \
    PURE(FILE_NARROW_WRITE, "file.narrow_write(files: FileWrite, folder: Text) -> FileWrite", "A capability limited to a sub-folder.") \
    EFFECT(CONSOLE_PRINT, "console.print(console: Console, line: Text) -> Unit", "Write a line to standard output.") \
    EFFECT(CONSOLE_ERROR, "console.error(console: Console, line: Text) -> Unit", "Write a line to standard error.") \
    EFFECT(CONSOLE_READ_LINE, "console.read_line(console: Console) -> Option<Text>", "Read a line from standard input; None at the end.") \
    EFFECT(FILE_READ, "file.read(files: FileRead, path: Text) -> Result<Text, Text>", "Read a UTF-8 file.") \
    EFFECT(FILE_READ_BYTES, "file.read_bytes(files: FileRead, path: Text) -> Result<Bytes, Text>", "Read any file.") \
    EFFECT(FILE_WRITE_BYTES, "file.write_bytes(files: FileWrite, path: Text, content: Bytes) -> Result<Unit, Text>", "Create or replace a file.") \
    EFFECT(FILE_APPEND, "file.append(files: FileWrite, path: Text, content: Bytes) -> Result<Unit, Text>", "Add to the end of a file, creating it if needed.") \
    EFFECT(FILE_LIST, "file.list(files: FileRead, path: Text) -> Result<List<Text>, Text>", "Sorted names in a folder; `.` is the granted folder.") \
    EFFECT(FILE_WRITE, "file.write(files: FileWrite, path: Text, content: Text) -> Result<Unit, Text>", "Create or replace a file.") \
    EFFECT(FILE_REMOVE, "file.remove(files: FileWrite, path: Text) -> Result<Unit, Text>", "Delete a file.") \
    EFFECT(ENV_GET, "env.get(env: Env, name: Text) -> Option<Text>", "Read a granted environment variable.") \
    EFFECT(CLOCK_NOW_MS, "clock.now_ms(clock: Clock) -> Int", "Milliseconds since 1970-01-01 UTC.") \
    EFFECT(CLOCK_SLEEP_MS, "clock.sleep_ms(clock: Clock, duration: Int) -> Unit", "Pause; requires duration >= 0.") \
    EFFECT(RANDOM_INT, "random.int(random: Random, from: Int, to: Int) -> Int", "Uniform, from inclusive to exclusive; requires from < to. Fit for passwords and tokens, unless a seed is set.") \
    EFFECT(PROCESS_RUN, "process.run(process: Process, command: List<Text>, input: Text, timeout_ms: Int) -> Result<ProcessOutput, Text>", "Run a granted program directly, without a shell.") \
    EFFECT(NET_REQUEST, "net.request(net: Net, request: HttpRequest) -> Result<HttpResponse, Text>", "Send an HTTP or HTTPS request to a granted host. Redirects are returned, not followed.") \
    EFFECT(NET_UPLOAD, "net.upload(net: Net, files: FileRead, request: HttpRequest, path: Text) -> Result<HttpResponse, Text>", "Send a file of any size as the body of a request whose own body is empty.") \
    EFFECT(NET_STREAM, "net.stream(net: Net, request: HttpRequest) -> List<HttpEvent>", "The events of an HTTP exchange. A for loop gets each one as it happens; leaving the loop ends the exchange.")

#define AS_ID(id, sig, doc) B_##id,
typedef enum { BUILTINS(AS_ID, AS_ID) B_COUNT } BuiltinId;
#undef AS_ID

typedef struct Builtin {
    BuiltinId id;
    bool effect;
    const char *sig, *doc;
    const char *ns, *name; /* interned */
    int nparams;
    const char *param_names[4];
    Type *params[4];
    Type *result;
} Builtin;

Builtin *builtin_table(void);
#define builtins (builtin_table())

/* Types that builtins mention, declared in Factory itself. */
#define PRELUDE_SOURCE                    \
    "record ProcessOutput {\n"            \
    "    exit_code: Int,\n"               \
    "    stdout: Text,\n"                 \
    "    stderr: Text,\n"                 \
    "}\n"                              \
    "\n"                               \
    "record DateParts {\n"             \
    "    year: Int,\n"                 \
    "    month: Int,\n"                \
    "    day: Int,\n"                  \
    "    hour: Int,\n"                 \
    "    minute: Int,\n"               \
    "    second: Int,\n"               \
    "    millisecond: Int,\n"          \
    "}\n"                              \
    "\n"                               \
    "record HttpRequest {\n"           \
    "    method: Text,\n"              \
    "    url: Text,\n"                 \
    "    headers: Map<Text, Text>,\n"  \
    "    body: Bytes,\n"               \
    "    timeout_ms: Int,\n"           \
    "}\n"                              \
    "\n"                               \
    "record HttpResponse {\n"          \
    "    status: Int,\n"               \
    "    headers: Map<Text, Text>,\n"  \
    "    body: Bytes,\n"               \
    "}\n"                              \
    "\n"                               \
    "enum HttpEvent {\n"               \
    "    Started(status: Int, headers: Map<Text, Text>),\n" \
    "    Data(bytes: Bytes),\n"        \
    "    Finished,\n"                  \
    "    Failed(problem: Text),\n"     \
    "}\n"

#endif
