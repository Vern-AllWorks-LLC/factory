const most = 999;

function bottles(n: number): string {
  if (n === 0) return "no more bottles of beer";
  return n === 1 ? "1 bottle of beer" : `${n} bottles of beer`;
}

function verse(n: number): string {
  const it = n === 1 ? "it" : "one";
  return `${bottles(n)} on the wall, ${bottles(n)}.\nTake ${it} down and pass it around, ${bottles(n - 1)} on the wall.\n`;
}

const text = process.argv[2] ?? "99";
const start = /^\d+$/.test(text) ? Number(text) : -1;
if (start < 0 || start > most) {
  console.error(`give a number from 0 to ${most}`);
  process.exitCode = 2;
} else {
  for (let n = start; n > 0; n--) console.log(verse(n));
  console.log("No more bottles of beer on the wall, no more bottles of beer.");
  console.log(`Go to the store and buy some more, ${bottles(start)} on the wall.`);
}
