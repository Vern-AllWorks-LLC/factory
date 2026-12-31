interface Story {
  title: string;
  link: string;
}

const sources = [
  { name: "NPR News", url: "https://feeds.npr.org/1001/rss.xml" },
  { name: "NPR National", url: "https://feeds.npr.org/1003/rss.xml" },
  { name: "PBS NewsHour", url: "https://www.pbs.org/newshour/feeds/rss/headlines" },
];

const names: Record<string, string> = { amp: "&", lt: "<", gt: ">", quot: '"', apos: "'", nbsp: "\u00a0" };

function unescape(text: string): string {
  return text.replace(/&(?:#x([0-9a-f]+)|#(\d+)|(\w+));/gi, (all, hex, decimal, name) => {
    if (name) return names[name] ?? all;
    const code = hex ? parseInt(hex, 16) : Number(decimal);
    return code > 0 && code <= 0x10ffff ? String.fromCodePoint(code) : all;
  });
}

function between(text: string, open: string, close: string): string | undefined {
  const from = text.indexOf(open);
  const to = from < 0 ? -1 : text.indexOf(close, from + open.length);
  return to < 0 ? undefined : text.slice(from + open.length, to);
}

function content(xml: string, name: string): string {
  const inside = between(xml, `<${name}>`, `</${name}>`) ?? "";
  const text = between(inside, "<![CDATA[", "]]>") ?? unescape(inside.trim());
  // Control characters can do more in a terminal than show.
  return text.replace(/[\u0000-\u001f\u007f-\u009f]/g, " ").trim();
}

async function gather(url: string): Promise<Story[]> {
  const reply = await fetch(url, { signal: AbortSignal.timeout(15000), redirect: "manual" });
  if (reply.status !== 200) throw new Error(`status ${reply.status}`);
  const xml = await reply.text();
  return xml
    .split("<item>")
    .slice(1)
    .filter((piece) => piece.includes("</item>"))
    .map((piece) => piece.slice(0, piece.indexOf("</item>")))
    .map((item) => ({ title: content(item, "title"), link: content(item, "link") }))
    .filter((story) => story.title !== "");
}

const count = Number(process.argv[2] ?? "5");
if (!Number.isInteger(count) || count < 1) {
  console.error("give the number of headlines, such as 5");
  process.exitCode = 2;
} else {
  const pages = await Promise.allSettled(sources.map((source) => gather(source.url)));
  const seen = new Set<string>();
  pages.forEach((page, i) => {
    console.log(sources[i]!.name);
    if (page.status === "rejected") {
      console.error(`  ${(page.reason as Error).message}`);
      return;
    }
    for (const story of page.value.filter((s) => !seen.has(s.title)).slice(0, count)) {
      console.log(`  ${story.title}\n    ${story.link}`);
      seen.add(story.title);
    }
  });
  if (pages.every((page) => page.status === "rejected")) process.exitCode = 1;
}
