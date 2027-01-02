use std::collections::HashMap;

fn fib(n: i64) -> i64 {
    if n < 2 { n } else { fib(n - 1) + fib(n - 2) }
}

fn longest_collatz(limit: i64) -> i64 {
    let (mut best, mut most) = (0, 0);
    for start in 1..limit {
        let (mut n, mut length) = (start, 1);
        while n != 1 {
            n = if n % 2 == 0 { n / 2 } else { 3 * n + 1 };
            length += 1;
        }
        if length > most {
            most = length;
            best = start;
        }
    }
    best
}

fn count_primes(limit: usize) -> i64 {
    let mut composite = vec![false; limit];
    let mut count = 0;
    for i in 2..limit {
        if !composite[i] {
            count += 1;
            for multiple in (i * i..limit).step_by(i) {
                composite[multiple] = true;
            }
        }
    }
    count
}

fn distance(a: &[i64], b: &[i64]) -> i64 {
    let mut row: Vec<i64> = (0..=b.len() as i64).collect();
    for i in 0..a.len() {
        let (mut left, mut corner) = (i as i64 + 1, i as i64);
        for j in 0..b.len() {
            let above = row[j + 1];
            let cost = if a[i] == b[j] { 0 } else { 1 };
            row[j] = left;
            left = (left.min(above) + 1).min(corner + cost);
            corner = above;
        }
        row[b.len()] = left;
    }
    row[b.len()]
}

fn letters(n: i64, step: i64) -> Vec<i64> {
    (0..n).map(|i| i * step % 26).collect()
}

fn products(n: i64) -> i64 {
    let xs: Vec<f64> = (0..n).map(|i| (i % 10) as f64).collect();
    let mut total = 0.0;
    for _ in 0..10 {
        for x in &xs {
            total += x * x;
        }
    }
    total as i64
}

fn tally(n: i64) -> i64 {
    let mut counts: HashMap<i64, i64> = HashMap::new();
    let mut x = 1;
    for _ in 0..n {
        x = x * 16807 % 2147483647;
        *counts.entry(x % 1000).or_insert(0) += 1;
    }
    counts.values().copied().max().unwrap_or(0)
}

fn distinct_keys(n: i64) -> i64 {
    let mut last: HashMap<i64, i64> = HashMap::new();
    let mut x = 1;
    for i in 0..n {
        x = x * 16807 % 2147483647;
        last.insert(x, i);
    }
    last.len() as i64
}

fn sort(n: i64) -> i64 {
    let mut xs = Vec::new();
    let mut x = 1i64;
    for _ in 0..n {
        x = x * 16807 % 2147483647;
        xs.push(x);
    }
    xs.sort();
    xs.iter().fold(0, |sum, y| (sum * 31 + y) % 1000003)
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    let n: i64 = args[2].parse().unwrap();
    println!("{}", match args[1].as_str() {
        "calls" => fib(n),
        "loop" => longest_collatz(n),
        "primes" => count_primes(n as usize),
        "distance" => distance(&letters(n, 7), &letters(n, 11)),
        "products" => products(n),
        "map" => tally(n),
        "keys" => distinct_keys(n),
        "sort" => sort(n),
        name => panic!("there is no computation `{name}`"),
    });
}
