import { readFile } from "node:fs/promises";

const decoder = new TextDecoder("utf-8", { fatal: true });
const pages = await Promise.allSettled(process.argv.slice(2).map(async (name) => decoder.decode(await readFile(name))));
const counts = new Map<string, number>();
for (const page of pages) {
  if (page.status === "rejected") {
    console.error(String(page.reason));
    process.exitCode = 1;
    continue;
  }
  const text = page.value.replace(/[A-Z]+/g, (letters) => letters.toLowerCase());
  for (const [word] of text.matchAll(/[a-z'\u{c0}-\u{10ffff}]+/gu)) counts.set(word, (counts.get(word) ?? 0) + 1);
}
const top = [...counts].sort(([a, m], [b, n]) => n - m || (a < b ? -1 : 1)).slice(0, 10);
for (const [word, times] of top) console.log(`${times} ${word}`);
