const patience = 10000;

const names: Record<string, string> = { amp: "&", lt: "<", gt: ">", quot: '"', apos: "'" };
const unescape = (text: string): string => text.replace(/&(\w+);/g, (all, name) => names[name] ?? all);
const get = (method: string, url: string): Promise<Response> =>
  fetch(url, { method, redirect: "manual", signal: AbortSignal.timeout(patience) });

function links(page: string, host: string): string[] {
  const found = new Set<string>();
  for (const piece of page.split('href="').slice(1)) {
    let url = unescape(piece.split('"')[0]!).split("#")[0]!;
    if (url.startsWith("/") && !url.startsWith("//")) url = host + url;
    if (url.startsWith(`${host}/`)) found.add(url);
  }
  return [...found];
}

async function main(page: string): Promise<number> {
  let body: string;
  try {
    body = await (await get("GET", page)).text();
  } catch (problem) {
    console.error((problem as Error).message);
    return 2;
  }
  const found = links(body, page.split("/").slice(0, 3).join("/"));
  const deadline = Date.now() + patience * 6;
  const verdicts: string[] = [];
  let next = 0;
  const worker = async (): Promise<void> => {
    while (next < found.length) {
      const i = next++;
      try {
        const status = Date.now() > deadline ? 0 : (await get("HEAD", found[i]!)).status;
        verdicts[i] = status === 0 ? "no answer in time" : status < 400 ? "ok" : `status ${status}`;
      } catch (problem) {
        verdicts[i] = (problem as Error).message;
      }
    }
  };
  await Promise.all(Array.from({ length: 8 }, worker));
  found.forEach((url, i) => console.log(`${verdicts[i]}  ${url}`));
  const broken = verdicts.filter((v) => v !== "ok").length;
  console.log(`${found.length} links, ${broken} broken`);
  return Math.min(broken, 1);
}

process.exitCode = await main(process.argv[2] ?? "");
