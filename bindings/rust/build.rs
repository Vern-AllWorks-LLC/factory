// Compiles the C sources with $CC, or cc. Set FACTORY_LIB_DIR to link with a
// libfactory.a that is already built.
// Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
use std::{env, path::PathBuf, process::Command};

const FILES: &[&str] = &[
    "api", "cache", "check", "clone", "dates", "diag", "fmt", "host", "interp", "json", "maps", "net", "net_win", "os_posix", "os_win", "parallel", "parse",
    "patterns", "project", "prove", "query", "regex", "secure", "testgen", "util", "verify",
];

fn run(command: &mut Command) {
    let status = command.status().unwrap_or_else(|e| panic!("cannot run {command:?}: {e}"));
    assert!(status.success(), "{command:?} failed");
}

fn main() {
    println!("cargo:rerun-if-env-changed=FACTORY_LIB_DIR");
    println!("cargo:rustc-link-lib=static=factory");
    let os = env::var("CARGO_CFG_TARGET_OS").unwrap();
    let system: &[&str] = match os.as_str() {
        "windows" => &["bcrypt", "winhttp", "pthread"],
        "macos" | "ios" => &[],
        "android" => &["m", "dl"],
        _ => &["m", "dl", "pthread"],
    };
    if let Ok(dir) = env::var("FACTORY_LIB_DIR") {
        println!("cargo:rustc-link-search=native={dir}");
    } else {
        let src = PathBuf::from(env::var("CARGO_MANIFEST_DIR").unwrap()).join("../../src");
        let out = PathBuf::from(env::var("OUT_DIR").unwrap());
        println!("cargo:rerun-if-changed={}", src.display());
        let cc = env::var("CC").unwrap_or_else(|_| "cc".into());
        let mut objects = Vec::new();
        for f in FILES {
            let object = out.join(format!("{f}.o"));
            run(Command::new(&cc)
                .args(["-std=c11", "-D_XOPEN_SOURCE=700", "-O2", "-fPIC", "-c", "-o"])
                .arg(&object)
                .arg(src.join(format!("{f}.c"))));
            objects.push(object);
        }
        run(Command::new(env::var("AR").unwrap_or_else(|_| "ar".into())).arg("rcs").arg(out.join("libfactory.a")).args(&objects));
        println!("cargo:rustc-link-search=native={}", out.display());
    }
    for lib in system {
        println!("cargo:rustc-link-lib={lib}");
    }
}
