use serde::{Deserialize, Serialize};
use std::error::Error;
use std::io::Write;
use std::path::Path;
use std::process::ExitCode;
use std::{env, fs, io};

#[derive(Serialize, Deserialize)]
struct Task {
    title: String,
    done: bool,
}

const STORE: &str = "todo.json";

fn act(args: &[String]) -> Result<Vec<Task>, Box<dyn Error>> {
    let mut tasks: Vec<Task> = if Path::new(STORE).exists() {
        serde_json::from_str(&fs::read_to_string(STORE)?)?
    } else {
        Vec::new()
    };
    match args.first().map_or("list", String::as_str) {
        "list" => return Ok(tasks),
        "add" => {
            let title = args[1..].join(" ").trim().to_string();
            if title.is_empty() {
                return Err("say what is to be done".into());
            }
            tasks.push(Task { title, done: false });
        }
        "done" => {
            let number = args.get(1).map_or("", String::as_str);
            let index = number.parse::<usize>().ok().and_then(|n| n.checked_sub(1));
            let task = index.and_then(|i| tasks.get_mut(i));
            task.ok_or_else(|| format!("no task has the number {number}"))?.done = true;
        }
        _ => return Err("use add, done or list".into()),
    }
    fs::write(STORE, serde_json::to_string(&tasks)? + "\n")?;
    Ok(tasks)
}

fn main() -> ExitCode {
    let args: Vec<String> = env::args().skip(1).collect();
    let tasks = match act(&args) {
        Ok(tasks) => tasks,
        Err(problem) => {
            eprintln!("{problem}");
            return ExitCode::FAILURE;
        }
    };
    let mut out = io::BufWriter::new(io::stdout().lock());
    for (i, task) in tasks.iter().enumerate() {
        let mark = if task.done { "x" } else { " " };
        let _ = writeln!(out, "[{mark}] {}. {}", i + 1, task.title);
    }
    ExitCode::SUCCESS
}
