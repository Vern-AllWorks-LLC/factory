// Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
import assert from "node:assert/strict";
import { fileURLToPath } from "node:url";
import { FactoryError, Program, type Result } from "factory-lang";

const folder = (process.env["FACTORY_TESTS"] ?? fileURLToPath(new URL("../../../../tests/embed", import.meta.url))) + "/";
const kind = (wanted: string) => (e: unknown) => e instanceof FactoryError && e.kind === wanted;

const shop = await Program.load(folder + "shop.fact", {
  host: {
    price: async ({ sku }: { sku: string }) => {
      if (sku !== "bolt") throw new Error("no such item\t🙂\n");
      return 25;
    },
  },
});
const total = (sku: string, count: number) => shop.call<Result<number>>("total", { lines: [{ sku, count }] });
assert.equal(await shop.call("divide", { a: 7, b: 2 }), 3);
await assert.rejects(shop.call("divide", { a: 7, b: 0 }), kind("requires_failed"));
await assert.rejects(shop.call("read", { path: "money.fact" }), kind("not_granted"));
await assert.rejects(shop.call("divide\nx"), TypeError);
assert.deepEqual(await total("bolt", 4), { Ok: 100 });
assert.deepEqual(await total("x", 4), { Err: "no such item\t🙂\n" });
assert.deepEqual(await Promise.all([1, 2, 3, 4].map((n) => total("bolt", n))), [25, 50, 75, 100].map((Ok) => ({ Ok })));
const answer = await shop.run<string>("greet", { name: "é\u2028🙂" });
assert.equal(answer.result, "HELLO é\u2028🙂!");
assert.equal(answer.stdout, "greeting é\u2028🙂\n");
assert.match((await shop.call<{ Ok: string }>("read", { path: "money.fact" }, { allow_read: folder })).Ok, /shout/);
assert.ok(shop.schema.some((s) => (s as { name: string }).name === "divide"));
const last = total("bolt", 5);
await shop.close();
assert.deepEqual(await last, { Ok: 125 });
await assert.rejects(shop.call("divide", { a: 1, b: 1 }), kind("ended"));
await assert.rejects(Program.load(folder + "api_test.c"), kind("program_errors"));
await assert.rejects(Program.load(folder + "shop.fact", { factory: "no-such-program" }));
console.log("typescript: all passed");
