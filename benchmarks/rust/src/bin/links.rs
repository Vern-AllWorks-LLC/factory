use std::process::ExitCode;
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::Mutex;
use std::thread;
use std::time::{Duration, Instant};

const PATIENCE: Duration = Duration::from_secs(10);

fn unescape(text: &str) -> String {
    [("&lt;", "<"), ("&gt;", ">"), ("&quot;", "\""), ("&#39;", "'"), ("&amp;", "&")]
        .iter()
        .fold(text.to_string(), |t, (from, to)| t.replace(from, to))
}

fn links(page: &str, host: &str) -> Vec<String> {
    let mut found = Vec::new();
    for piece in page.split("href=\"").skip(1) {
        let target = unescape(piece.split('"').next().unwrap_or(""));
        let mut url = target.split('#').next().unwrap_or("").to_string();
        if url.starts_with('/') && !url.starts_with("//") {
            url.insert_str(0, host);
        }
        if url.strip_prefix(host).is_some_and(|rest| rest.starts_with('/')) && !found.contains(&url) {
            found.push(url);
        }
    }
    found
}

fn judge(agent: &ureq::Agent, url: &str, deadline: Instant) -> String {
    if Instant::now() > deadline {
        return "no answer in time".into();
    }
    match agent.head(url).call() {
        Ok(_) => "ok".into(),
        Err(ureq::Error::Status(status, _)) => format!("status {status}"),
        Err(problem) => problem.to_string(),
    }
}

fn main() -> ExitCode {
    let page = std::env::args().nth(1).unwrap_or_default();
    let agent = ureq::AgentBuilder::new().redirects(0).timeout(PATIENCE).build();
    let reply = agent.get(&page).call().map_err(|e| e.to_string()).and_then(|r| r.into_string().map_err(|e| e.to_string()));
    let body = match reply {
        Ok(body) => body,
        Err(problem) => {
            eprintln!("{problem}");
            return ExitCode::from(2);
        }
    };
    let host = page.split('/').take(3).collect::<Vec<_>>().join("/");
    let found = links(&body, &host);
    let deadline = Instant::now() + PATIENCE * 6;
    let next = AtomicUsize::new(0);
    let verdicts = Mutex::new(vec![String::new(); found.len()]);
    thread::scope(|scope| {
        for _ in 0..8.min(found.len()) {
            scope.spawn(|| {
                while let Some((i, url)) = Some(next.fetch_add(1, Ordering::Relaxed)).and_then(|i| Some((i, found.get(i)?))) {
                    let verdict = judge(&agent, url, deadline);
                    verdicts.lock().expect("a task panicked")[i] = verdict;
                }
            });
        }
    });
    let verdicts = verdicts.into_inner().expect("a task panicked");
    for (verdict, url) in verdicts.iter().zip(&found) {
        println!("{verdict}  {url}");
    }
    let broken = verdicts.iter().filter(|v| *v != "ok").count();
    println!("{} links, {broken} broken", found.len());
    ExitCode::from(u8::from(broken > 0))
}
