use std::collections::HashMap;
use std::process::ExitCode;
use std::{env, fs, thread};

fn is_letter(c: char) -> bool {
    c.is_ascii_lowercase() || c == '\'' || c > '\u{bf}'
}

fn main() -> ExitCode {
    let names: Vec<String> = env::args().skip(1).collect();
    let pages: Vec<_> = thread::scope(|scope| {
        let readers: Vec<_> = names.iter().map(|name| scope.spawn(move || fs::read_to_string(name))).collect();
        readers.into_iter().map(|r| r.join().expect("a reader panicked")).collect()
    });
    let mut counts: HashMap<String, u64> = HashMap::new();
    let mut status = ExitCode::SUCCESS;
    for (page, name) in pages.into_iter().zip(&names) {
        match page {
            Ok(text) => {
                for word in text.to_ascii_lowercase().split(|c| !is_letter(c)).filter(|w| !w.is_empty()) {
                    match counts.get_mut(word) {
                        Some(n) => *n += 1,
                        None => {
                            counts.insert(word.to_string(), 1);
                        }
                    }
                }
            }
            Err(problem) => {
                eprintln!("{name}: {problem}");
                status = ExitCode::FAILURE;
            }
        }
    }
    let mut top: Vec<_> = counts.into_iter().collect();
    top.sort_by(|a, b| b.1.cmp(&a.1).then_with(|| a.0.cmp(&b.0)));
    for (word, times) in top.iter().take(10) {
        println!("{times} {word}");
    }
    status
}
