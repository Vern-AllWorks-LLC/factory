use rand::Rng;
use std::cmp::Ordering;
use std::io;
use std::process::ExitCode;

fn main() -> io::Result<ExitCode> {
    let number = rand::rng().random_range(1..=100);
    println!("I am thinking of a number from 1 to 100.");
    let mut tries = 0;
    for line in io::stdin().lines() {
        let Ok(guess) = line?.trim().parse::<i64>() else {
            println!("That is not a number.");
            continue;
        };
        tries += 1;
        match guess.cmp(&number) {
            Ordering::Less => println!("Too low."),
            Ordering::Greater => println!("Too high."),
            Ordering::Equal => {
                println!("Right, after {tries}!");
                return Ok(ExitCode::SUCCESS);
            }
        }
        if tries == 10 {
            println!("It was {number}.");
            break;
        }
    }
    Ok(ExitCode::FAILURE)
}
