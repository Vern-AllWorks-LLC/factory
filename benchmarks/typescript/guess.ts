import { randomInt } from "node:crypto";
import { createInterface } from "node:readline";

async function main(): Promise<number> {
  const secret = randomInt(1, 101);
  console.log("I am thinking of a number from 1 to 100.");
  let tries = 0;
  for await (const line of createInterface({ input: process.stdin })) {
    const text = line.trim();
    if (!/^-?\d+$/.test(text)) {
      console.log("That is not a number.");
      continue;
    }
    const guess = Number(text);
    tries++;
    if (guess === secret) {
      console.log(`Right, after ${tries}!`);
      return 0;
    }
    console.log(guess < secret ? "Too low." : "Too high.");
    if (tries === 10) {
      console.log(`It was ${secret}.`);
      return 1;
    }
  }
  return 1;
}

process.exitCode = await main();
