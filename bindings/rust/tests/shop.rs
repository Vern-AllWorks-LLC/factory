// Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
use factory_lang::{Error, Program};

const FOLDER: &str = concat!(env!("CARGO_MANIFEST_DIR"), "/../../tests/embed");

#[test]
fn shop() {
    let mut shop = Program::load(&format!("{FOLDER}/shop.fact")).unwrap();
    assert!(shop.call("divide", r#"{"a": 7, "b": 2}"#, "{}").unwrap().contains(r#""result":3,"#));
    assert!(matches!(shop.call("divide", r#"{"a": 7, "b": 0}"#, "{}"), Err(Error::Call(a)) if a.contains("requires_failed")));
    assert!(matches!(shop.call("total", r#"{"lines": []}"#, "{}"), Err(Error::Call(a)) if a.contains("not_granted")));
    assert_eq!(shop.call("divide\0", "{}", "{}"), Err(Error::Nul));
    shop.set_host(|function, arguments| match (function, arguments) {
        ("price", a) if a.contains("bolt") => Ok("25".into()),
        ("price", a) if a.contains("panic") => panic!("oh no"),
        _ => Err("no such item 🙂".into()),
    });
    let total = |sku: &str, n: i32| shop.call("total", &format!(r#"{{"lines": [{{"sku": "{sku}", "count": {n}}}]}}"#), "{}").unwrap();
    assert!(total("bolt", 4).contains(r#"{"Ok":100}"#));
    assert!(total("gold", 4).contains(r#"{"Err":"no such item 🙂"}"#));
    assert!(total("panic", 4).contains("the host panicked"));
    std::thread::scope(|s| {
        for n in 0..8 {
            let total = &total;
            s.spawn(move || (0..20).for_each(|_| assert!(total("bolt", n).contains(&format!(r#"{{"Ok":{}}}"#, 25 * n)))));
        }
    });
    let options = format!(r#"{{"allow_read": "{}"}}"#, FOLDER.replace('\\', "/"));
    assert!(shop.call("read", r#"{"path": "money.fact"}"#, &options).unwrap().contains("shout"));
}

#[test]
fn text() {
    let p = Program::from_text("m.fact", r#"import a from "a.fact"; fn f() -> Int { return a.one(); }"#, r#"{"a.fact": "fn one() -> Int { return 1; }"}"#).unwrap();
    assert!(p.call("f", "{}", "{}").unwrap().contains(r#""result":1,"#));
    assert!(matches!(Program::from_text("m.fact", "fn f() -> Int { return x; }", "{}"), Err(Error::Program(d)) if d.contains("UNKNOWN_NAME")));
}
