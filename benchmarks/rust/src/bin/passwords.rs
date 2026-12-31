use rand::seq::IndexedRandom;
use std::process::ExitCode;

const LETTERS: &[u8] = b"abcdefghijkmnopqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789";

fn main() -> ExitCode {
    let size = std::env::args().nth(1).map_or(Some(20), |a| a.parse::<usize>().ok());
    let Some(size) = size.filter(|n| (12..=128).contains(n)) else {
        eprintln!("give a length from 12 to 128");
        return ExitCode::from(2);
    };
    let mut rng = rand::rng(); // seeded by the system, and fit for secrets
    let password: String = (0..size).filter_map(|_| LETTERS.choose(&mut rng)).map(|b| *b as char).collect();
    println!("{password}");
    ExitCode::SUCCESS
}
