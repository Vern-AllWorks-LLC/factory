"""Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License."""
import gc, sys, threading
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import factory_lang as f

folder = Path(__file__).resolve().parent.parent.parent / "tests" / "embed"


def fails(kind, error, fn):
    try:
        fn()
    except error as e:
        assert getattr(e, "kind", None) == kind or kind in str(e), e
    else:
        raise AssertionError(f"no {error.__name__}")


shop = f.load(folder / "shop.fact")
assert f.version() == "0.6.0"
assert shop.call("divide", a=7, b=2) == 3
fails("requires_failed", f.Fault, lambda: shop.call("divide", a=7, b=0))
fails("not_granted", f.Refused, lambda: shop.call("total", lines=[]))
fails("bad_arguments", f.Refused, lambda: shop.call("divide", a=7))
answer = shop.run("greet", name="🙂", title=None)
assert answer["result"] == "HELLO 🙂!" and answer["stdout"] == "greeting 🙂\n"
prices = {"bolt": 25}
shop.host["price"] = lambda sku: prices[sku]
line = lambda sku, count: {"sku": sku, "count": count}
assert shop.call("total", lines=[line("bolt", 4)]) == {"Ok": 100}
assert shop.call("total", lines=[line("gold", 4)]) == {"Err": "'gold'"}
assert shop.call("total_at_once", lines=[line("bolt", 1)] * 20) == [{"Ok": 25}] * 20
assert "shout" in shop.call("read", path="money.fact", options={"allow_read": str(folder)})["Ok"]
assert any(s["name"] == "divide" for s in shop.schema)
results = []
threads = [threading.Thread(target=lambda n=n: results.append(shop.call("total", lines=[line("bolt", n)])["Ok"] == 25 * n)) for n in range(8)]
[t.start() for t in threads]
[t.join() for t in threads]
assert results == [True] * 8
assert f.loads('import a from "a.fact"; fn f() -> Int { return a.one(); }', modules={"a.fact": "fn one() -> Int { return 1; }"}).call("f") == 1
fails("UNKNOWN_NAME", f.ProgramError, lambda: f.loads("fn f() -> Int { return x; }"))
del shop
gc.collect()
print("python: all passed")
