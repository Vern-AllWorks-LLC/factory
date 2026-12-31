use std::collections::HashSet;
use std::error::Error;
use std::process::ExitCode;
use std::thread;
use std::time::Duration;

struct Story {
    title: String,
    link: String,
}

const SOURCES: [(&str, &str); 3] = [
    ("NPR News", "https://feeds.npr.org/1001/rss.xml"),
    ("NPR National", "https://feeds.npr.org/1003/rss.xml"),
    ("PBS NewsHour", "https://www.pbs.org/newshour/feeds/rss/headlines"),
];

fn reference(name: &str) -> Option<char> {
    if let Some(number) = name.strip_prefix('#') {
        let code = match number.strip_prefix(['x', 'X']) {
            Some(hex) => u32::from_str_radix(hex, 16),
            None => number.parse(),
        };
        return code.ok().and_then(char::from_u32);
    }
    Some(match name {
        "amp" => '&',
        "lt" => '<',
        "gt" => '>',
        "quot" => '"',
        "apos" => '\'',
        "nbsp" => '\u{a0}',
        _ => return None,
    })
}

fn unescape(text: &str) -> String {
    let mut out = String::with_capacity(text.len());
    let mut rest = text;
    while let Some(at) = rest.find('&') {
        out.push_str(&rest[..at]);
        rest = &rest[at..];
        match rest.find(';').and_then(|end| Some((reference(&rest[1..end])?, end))) {
            Some((c, end)) => {
                out.push(c);
                rest = &rest[end + 1..];
            }
            None => {
                out.push('&');
                rest = &rest[1..];
            }
        }
    }
    out + rest
}

fn between<'a>(text: &'a str, open: &str, close: &str) -> Option<&'a str> {
    Some(text.split_once(open)?.1.split_once(close)?.0)
}

fn content(xml: &str, name: &str) -> String {
    let inside = between(xml, &format!("<{name}>"), &format!("</{name}>")).unwrap_or("").trim();
    let text = between(inside, "<![CDATA[", "]]>").map_or_else(|| unescape(inside), str::to_string);
    // Control characters can do more in a terminal than show.
    text.replace(char::is_control, " ").trim().to_string()
}

fn gather(url: &str) -> Result<Vec<Story>, String> {
    let get = || -> Result<String, Box<dyn Error>> { Ok(ureq::get(url).timeout(Duration::from_secs(15)).call()?.into_string()?) };
    let xml = get().map_err(|problem| problem.to_string())?;
    let items = xml.split("<item>").skip(1).filter_map(|piece| Some(piece.split_once("</item>")?.0));
    let stories = items.map(|item| Story { title: content(item, "title"), link: content(item, "link") });
    Ok(stories.filter(|s| !s.title.is_empty()).collect())
}

fn main() -> ExitCode {
    let count = std::env::args().nth(1).map_or(Some(5), |a| a.parse::<usize>().ok());
    let Some(count) = count.filter(|n| *n > 0) else {
        eprintln!("give the number of headlines, such as 5");
        return ExitCode::from(2);
    };
    let pages: Vec<_> = thread::scope(|scope| {
        let tasks = SOURCES.map(|(_, url)| scope.spawn(move || gather(url)));
        tasks.into_iter().map(|t| t.join().expect("a task panicked")).collect()
    });
    let mut seen = HashSet::new();
    let mut failures = 0;
    for ((name, _), page) in SOURCES.iter().zip(&pages) {
        println!("{name}");
        match page {
            Ok(stories) => {
                let fresh: Vec<_> = stories.iter().filter(|s| !seen.contains(&s.title)).take(count).collect();
                for story in fresh {
                    println!("  {}\n    {}", story.title, story.link);
                    seen.insert(&story.title);
                }
            }
            Err(problem) => {
                eprintln!("  {problem}");
                failures += 1;
            }
        }
    }
    ExitCode::from(u8::from(failures == SOURCES.len()))
}
