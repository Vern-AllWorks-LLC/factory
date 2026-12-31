use std::process::ExitCode;
use std::{env, fs, io};

fn escape(text: &str) -> String {
    let mut out = String::with_capacity(text.len());
    for c in text.chars() {
        match c {
            '&' => out.push_str("&amp;"),
            '<' => out.push_str("&lt;"),
            '>' => out.push_str("&gt;"),
            '"' => out.push_str("&quot;"),
            '\'' => out.push_str("&#39;"),
            _ => out.push(c),
        }
    }
    out
}

fn body(notes: &str) -> String {
    let mut out = String::new();
    let mut in_list = false;
    for block in notes.split('\n') {
        let line = block.trim();
        let item = line.strip_prefix("- ");
        if item.is_some() != in_list {
            in_list = item.is_some();
            out += if in_list { "<ul>\n" } else { "</ul>\n" };
        }
        if let Some(rest) = item {
            out += &format!("<li>{}</li>\n", escape(rest.trim()));
        } else if let Some(rest) = line.strip_prefix("# ") {
            out += &format!("<h1>{}</h1>\n", escape(rest.trim()));
        } else if !line.is_empty() {
            out += &format!("<p>{}</p>\n", escape(line));
        }
    }
    if in_list {
        out += "</ul>\n";
    }
    out
}

fn convert(from: &str, to: &str) -> io::Result<()> {
    let notes = fs::read_to_string(from)?;
    let head = format!("<!DOCTYPE html>\n<html lang=\"en\">\n<meta charset=\"utf-8\">\n<title>{}</title>\n", escape(from));
    fs::write(to, format!("{head}{}</html>\n", body(&notes)))
}

fn main() -> ExitCode {
    let args: Vec<String> = env::args().skip(1).collect();
    let [from, to] = args.as_slice() else {
        eprintln!("give a text file and the page to write");
        return ExitCode::from(2);
    };
    match convert(from, to) {
        Ok(()) => ExitCode::SUCCESS,
        Err(problem) => {
            eprintln!("{problem}");
            ExitCode::FAILURE
        }
    }
}
