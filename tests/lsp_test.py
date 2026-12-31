#!/usr/bin/env python3
"""A session with the language server. Usage: tests/lsp_test.py FACTORY
Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License."""
import json, os, subprocess, sys, tempfile
from pathlib import Path

factory = os.path.abspath(sys.argv[1])
tmp = tempfile.TemporaryDirectory()
root = Path(os.path.realpath(tmp.name))
server = subprocess.Popen([factory, "lsp"], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
number = checks = 0


def send(message):
    body = json.dumps(message, ensure_ascii=False).encode()
    server.stdin.write(b"Content-Length: %d\r\n\r\n" % len(body) + body)
    server.stdin.flush()


def receive():
    length = 0
    while (line := server.stdout.readline().strip()):
        length = int(line.split(b":")[1])
    return json.loads(server.stdout.read(length))


def ask(method, **params):
    global number
    number += 1
    send({"jsonrpc": "2.0", "id": number, "method": method, "params": params})
    reply = receive()
    assert reply["id"] == number, reply
    return reply.get("result", reply.get("error"))


def tell(method, notices=1, **params):
    send({"jsonrpc": "2.0", "method": method, "params": params})
    return [receive()["params"] for _ in range(notices)]


def expect(what, ok):
    global checks
    checks += 1
    if not ok:
        sys.exit(f"FAIL lsp {what}")


def where(text, mark, extra=0):
    before = text[: text.index(mark) + extra]
    line = before.split("\n")[-1]
    return {"line": before.count("\n"), "character": len(line.encode("utf-16-le")) // 2}


def cut(text, r):
    lines = text.split("\n")
    line = lines[r["start"]["line"]].encode("utf-16-le")
    return line[r["start"]["character"] * 2 : r["end"]["character"] * 2].decode("utf-16-le")


lib = '// Doubles.\nfn twice(n: Int) -> Int {\n    return n * 2;\n}\n'
main = '''import lib from "lib.fact";

record Point {
    x: Int,
}

fn go(p: Point) -> Int {
    let smile: Text = "🙂"; let size: Int = text.length(smile) + p.x;
    match Some(size) {
        Some(value) => {
            return lib.twice(value);
        }
        None => {
            return size;
        }
    }
}
'''
(root / "lib.fact").write_text(lib)
uri, lib_uri = (root / "main.fact").as_uri(), (root / "lib.fact").as_uri()
doc = {"uri": uri}

expect("initialize", ask("initialize", capabilities={})["capabilities"]["hoverProvider"])
tell("initialized", 0)
[d] = tell("textDocument/didOpen", textDocument={"uri": uri, "text": main})
expect("diagnostics", [x["code"] for x in d["diagnostics"]] == ["NOT_CANONICAL"] and d["uri"] == uri)
hover = ask("textDocument/hover", textDocument=doc, position=where(main, "twice(value)", 2))["contents"]["value"]
expect("hover on a function", "fn twice(n: Int) -> Int" in hover and "Doubles." in hover)
hover = ask("textDocument/hover", textDocument=doc, position=where(main, "text.length", 6))["contents"]["value"]
expect("hover on a builtin", "Number of code points." in hover)
expect("hover on a value", "Int" in ask("textDocument/hover", textDocument=doc, position=where(main, "(size)", 2))["contents"]["value"])
expect("hover on nothing", ask("textDocument/hover", textDocument=doc, position={"line": 1, "character": 0}) is None)
there = ask("textDocument/definition", textDocument=doc, position=where(main, "twice(value)", 2))
expect("definition in another file", there["uri"] == lib_uri and cut(lib, there["range"]) == "twice")
there = ask("textDocument/definition", textDocument=doc, position=where(main, "(size)", 2))
expect("definition after an emoji", there["uri"] == uri and cut(main, there["range"]) == "size" and there["range"]["start"]["character"] == 32)
there = ask("textDocument/definition", textDocument=doc, position=where(main, "twice(value)", 8))
expect("definition in a pattern", there["range"]["start"]["line"] == 9)
refs = ask("textDocument/references", textDocument=doc, position=where(main, "size:", 1), context={"includeDeclaration": True})
expect("references to a local", len(refs) == 3 and all(cut(main, r["range"]) == "size" for r in refs))
refs = ask("textDocument/references", textDocument=doc, position=where(main, "Point {", 1), context={"includeDeclaration": False})
expect("references to a type", len(refs) == 1)
changes = ask("textDocument/rename", textDocument=doc, position=where(main, "twice(value)", 1), newName="double")["changes"]
expect("rename across files", {k: len(v) for k, v in changes.items()} == {uri: 1, lib_uri: 1})
changes = ask("textDocument/rename", textDocument=doc, position=where(main, "(value)", 2), newName="inner")["changes"]
expect("rename a local", len(changes[uri]) == 2)
expect("rename to a taken name", "message" in ask("textDocument/rename", textDocument=doc, position=where(main, "(value)", 2), newName="size"))
expect("rename to a bad name", "message" in ask("textDocument/rename", textDocument=doc, position=where(main, "Point {", 1), newName="point"))
expect("symbols", [s["name"] for s in ask("textDocument/documentSymbol", textDocument=doc)] == ["Point", "go"])
[edit] = ask("textDocument/formatting", textDocument=doc, options={})
expect("formatting", '"🙂";\n    let size' in edit["newText"])
labels = {i["label"] for i in ask("textDocument/completion", textDocument=doc, position=where(main, "text.length", 5))}
expect("completion of a namespace", "length" in labels and "go" not in labels)
labels = {i["label"] for i in ask("textDocument/completion", textDocument=doc, position=where(main, "return size", 7))}
expect("completion of names", {"go", "Point", "lib", "list", "match", "HttpRequest"} <= labels)
broken = main.replace("let smile: Text", "let smile: string")
[d] = tell("textDocument/didChange", textDocument=doc, contentChanges=[{"text": broken}])
expect("an error", "UNKNOWN_TYPE" in [x["code"] for x in d["diagnostics"]])
spot = where(broken, "string", 1)
actions = ask("textDocument/codeAction", textDocument=doc, range={"start": spot, "end": spot}, context={"diagnostics": []})
expect("a fix", actions[0]["isPreferred"] and actions[0]["edit"]["changes"][uri][0]["newText"] == "Text")
tell("textDocument/didChange", textDocument=doc, contentChanges=[{"text": main}])
found = tell("textDocument/didOpen", 2, textDocument={"uri": lib_uri, "text": lib.replace("twice", "thrice")})
expect("an unsaved import", any("no function `twice`" in x["message"] for d in found if d["uri"] == uri for x in d["diagnostics"]))
tell("textDocument/didClose", 2, textDocument={"uri": lib_uri})
expect("an unknown method", ask("nothing/here")["code"] == -32601)
expect("a missing file", "message" in ask("textDocument/hover", textDocument={"uri": "file:///nowhere.fact"}, position={"line": 0, "character": 0}))
ask("shutdown")
send({"jsonrpc": "2.0", "method": "exit"})
expect("exit", server.wait(timeout=10) == 0)
print(f"lsp: {checks} checks passed")
