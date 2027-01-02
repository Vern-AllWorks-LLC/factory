function fib(n: number): number {
  return n < 2 ? n : fib(n - 1) + fib(n - 2);
}

function longestCollatz(limit: number): number {
  let best = 0, most = 0;
  for (let start = 1; start < limit; start++) {
    let n = start, length = 1;
    while (n !== 1) {
      n = n % 2 === 0 ? n / 2 : 3 * n + 1;
      length++;
    }
    if (length > most) {
      most = length;
      best = start;
    }
  }
  return best;
}

function countPrimes(limit: number): number {
  const composite: boolean[] = new Array(limit).fill(false);
  let count = 0;
  for (let i = 2; i < limit; i++) {
    if (composite[i]) continue;
    count++;
    for (let multiple = i * i; multiple < limit; multiple += i) composite[multiple] = true;
  }
  return count;
}

function distance(a: number[], b: number[]): number {
  const row = Array.from({ length: b.length + 1 }, (_, j) => j);
  for (let i = 0; i < a.length; i++) {
    let left = i + 1, corner = i;
    for (let j = 0; j < b.length; j++) {
      const above = row[j + 1], cost = a[i] === b[j] ? 0 : 1;
      row[j] = left;
      left = Math.min(left + 1, above + 1, corner + cost);
      corner = above;
    }
    row[b.length] = left;
  }
  return row[b.length];
}

function letters(n: number, step: number): number[] {
  return Array.from({ length: n }, (_, i) => (i * step) % 26);
}

function products(n: number): number {
  const xs = Array.from({ length: n }, (_, i) => i % 10);
  let total = 0;
  for (let k = 0; k < 10; k++) for (const x of xs) total += x * x;
  return total;
}

function tally(n: number): number {
  const counts = new Map<number, number>();
  let x = 1;
  for (let i = 0; i < n; i++) {
    x = (x * 16807) % 2147483647;
    counts.set(x % 1000, (counts.get(x % 1000) ?? 0) + 1);
  }
  return Math.max(0, ...counts.values());
}

function distinctKeys(n: number): number {
  const last = new Map<number, number>();
  let x = 1;
  for (let i = 0; i < n; i++) {
    x = (x * 16807) % 2147483647;
    last.set(x, i);
  }
  return last.size;
}

function sort(n: number): number {
  const xs: number[] = [];
  let x = 1;
  for (let i = 0; i < n; i++) {
    x = (x * 16807) % 2147483647;
    xs.push(x);
  }
  xs.sort((a, b) => a - b);
  return xs.reduce((sum, y) => (sum * 31 + y) % 1000003, 0);
}

const [name, size] = process.argv.slice(2);
const n = Number(size);
const computations: Record<string, () => number> = {
  calls: () => fib(n),
  loop: () => longestCollatz(n),
  primes: () => countPrimes(n),
  distance: () => distance(letters(n, 7), letters(n, 11)),
  products: () => products(n),
  map: () => tally(n),
  keys: () => distinctKeys(n),
  sort: () => sort(n),
};
console.log(computations[name]());
