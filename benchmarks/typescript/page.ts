import { readFileSync, writeFileSync } from "node:fs";

const names: Record<string, string> = { "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" };
const escape = (text: string): string => text.replace(/[&<>"']/g, (c) => names[c]!);

function body(notes: string): string {
  let out = "";
  let inList = false;
  for (const block of notes.replaceAll("\r\n", "\n").split("\n")) {
    const line = block.trim();
    const item = line.startsWith("- ");
    if (item !== inList) out += item ? "<ul>\n" : "</ul>\n";
    inList = item;
    if (item) out += `<li>${escape(line.slice(2).trim())}</li>\n`;
    else if (line.startsWith("# ")) out += `<h1>${escape(line.slice(2).trim())}</h1>\n`;
    else if (line) out += `<p>${escape(line)}</p>\n`;
  }
  return inList ? out + "</ul>\n" : out;
}

const [from, to, more] = process.argv.slice(2);
if (from === undefined || to === undefined || more !== undefined) {
  console.error("give a text file and the page to write");
  process.exitCode = 2;
} else {
  try {
    const notes = new TextDecoder("utf-8", { fatal: true }).decode(readFileSync(from));
    const head = `<!DOCTYPE html>\n<html lang="en">\n<meta charset="utf-8">\n<title>${escape(from)}</title>\n`;
    writeFileSync(to, `${head}${body(notes)}</html>\n`);
  } catch (problem) {
    console.error((problem as Error).message);
    process.exitCode = 1;
  }
}
