use std::io::{self, Write};
use std::process::ExitCode;

const MOST: u32 = 999;

fn bottles(n: u32) -> String {
    match n {
        0 => "no more bottles of beer".into(),
        1 => "1 bottle of beer".into(),
        _ => format!("{n} bottles of beer"),
    }
}

fn verse(n: u32) -> String {
    let it = if n == 1 { "it" } else { "one" };
    format!(
        "{0} on the wall, {0}.\nTake {it} down and pass it around, {1} on the wall.\n",
        bottles(n),
        bottles(n - 1)
    )
}

fn main() -> io::Result<ExitCode> {
    let start = std::env::args().nth(1).map_or(Some(99), |a| a.parse().ok());
    let Some(start) = start.filter(|n| *n <= MOST) else {
        eprintln!("give a number from 0 to {MOST}");
        return Ok(ExitCode::from(2));
    };
    let mut out = io::BufWriter::new(io::stdout().lock());
    for n in (1..=start).rev() {
        writeln!(out, "{}", verse(n))?;
    }
    writeln!(out, "No more bottles of beer on the wall, no more bottles of beer.")?;
    writeln!(out, "Go to the store and buy some more, {} on the wall.", bottles(start))?;
    out.flush()?;
    Ok(ExitCode::SUCCESS)
}
