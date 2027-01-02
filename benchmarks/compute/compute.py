import sys
from collections import Counter


def fib(n):
    return n if n < 2 else fib(n - 1) + fib(n - 2)


def longest_collatz(limit):
    best = most = 0
    for start in range(1, limit):
        n, length = start, 1
        while n != 1:
            n = n // 2 if n % 2 == 0 else 3 * n + 1
            length += 1
        if length > most:
            most, best = length, start
    return best


def count_primes(limit):
    composite = [False] * limit
    count = 0
    for i in range(2, limit):
        if not composite[i]:
            count += 1
            for multiple in range(i * i, limit, i):
                composite[multiple] = True
    return count


def distance(a, b):
    row = list(range(len(b) + 1))
    for i, x in enumerate(a):
        left, corner = i + 1, i
        for j, y in enumerate(b):
            above = row[j + 1]
            row[j] = left
            left = min(left + 1, above + 1, corner + (x != y))
            corner = above
        row[len(b)] = left
    return row[len(b)]


def letters(n, step):
    return [i * step % 26 for i in range(n)]


def products(n):
    xs = [float(i % 10) for i in range(n)]
    total = 0.0
    for _ in range(10):
        for x in xs:
            total += x * x
    return int(total)


def tally(n):
    counts = Counter()
    x = 1
    for _ in range(n):
        x = x * 16807 % 2147483647
        counts[x % 1000] += 1
    return max(counts.values(), default=0)


def distinct_keys(n):
    last = {}
    x = 1
    for i in range(n):
        x = x * 16807 % 2147483647
        last[x] = i
    return len(last)


def sort(n):
    xs = []
    x = 1
    for _ in range(n):
        x = x * 16807 % 2147483647
        xs.append(x)
    total = 0
    for y in sorted(xs):
        total = (total * 31 + y) % 1000003
    return total


name, n = sys.argv[1], int(sys.argv[2])
print({
    "calls": lambda: fib(n),
    "loop": lambda: longest_collatz(n),
    "primes": lambda: count_primes(n),
    "distance": lambda: distance(letters(n, 7), letters(n, 11)),
    "products": lambda: products(n),
    "map": lambda: tally(n),
    "keys": lambda: distinct_keys(n),
    "sort": lambda: sort(n),
}[name]())
