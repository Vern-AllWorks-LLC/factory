import { randomInt } from "node:crypto";

const letters = "abcdefghijkmnopqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789";
const size = Number(process.argv[2] ?? "20");
if (!Number.isInteger(size) || size < 12 || size > 128) {
  console.error("give a length from 12 to 128");
  process.exitCode = 2;
} else {
  console.log(Array.from({ length: size }, () => letters[randomInt(letters.length)]).join(""));
}
