//! Use programs written in Factory, a language for code that AI agents write.
//!
//! ```no_run
//! let mut shop = factory_lang::Program::load("shop.fact")?;
//! shop.set_host(|function, arguments| Ok("25".to_string()));
//! let answer = shop.call("total", r#"{"lines": []}"#, "{}")?;
//! # Ok::<(), factory_lang::Error>(())
//! ```
//!
//! Arguments, options and results are JSON text, to be used with any JSON
//! library. The options are described in `src/factory.h`.
//!
//! Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.

use std::ffi::{c_char, c_int, c_void, CStr, CString};
use std::fmt;
use std::panic::{catch_unwind, AssertUnwindSafe};

#[repr(C)]
struct RawProgram(c_void);
#[repr(C)]
struct RawReply(c_void);
type Callback = unsafe extern "C" fn(*mut c_void, *const c_char, *const c_char, *mut RawReply);

extern "C" {
    fn factory_version() -> *const c_char;
    fn factory_load_file(path: *const c_char) -> *mut RawProgram;
    fn factory_load_text(name: *const c_char, text: *const c_char, modules: *const c_char) -> *mut RawProgram;
    fn factory_unload(p: *mut RawProgram);
    fn factory_ok(p: *const RawProgram) -> c_int;
    fn factory_diagnostics(p: *const RawProgram) -> *const c_char;
    fn factory_schema(p: *const RawProgram) -> *const c_char;
    fn factory_call_with(
        p: *mut RawProgram, function: *const c_char, arguments: *const c_char, options: *const c_char,
        callback: Option<Callback>, context: *mut c_void,
    ) -> *mut c_char;
    fn factory_free(text: *mut c_char);
    fn factory_reply_ok(reply: *mut RawReply, json: *const c_char);
    fn factory_reply_error(reply: *mut RawReply, message: *const c_char);
}

/// Why something did not work. The text is JSON, except for `Nul`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Error {
    /// The program has errors: the list of diagnostics.
    Program(String),
    /// The function faulted, or the call was refused: the whole answer.
    Call(String),
    /// A text contains U+0000, which cannot be passed on.
    Nul,
}

impl fmt::Display for Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Error::Program(d) => write!(f, "the program has errors: {d}"),
            Error::Call(a) => write!(f, "the call failed: {a}"),
            Error::Nul => write!(f, "the text contains U+0000"),
        }
    }
}

impl std::error::Error for Error {}

fn c_text(s: &str) -> Result<CString, Error> {
    CString::new(s).map_err(|_| Error::Nul)
}

unsafe fn text(s: *const c_char) -> String {
    CStr::from_ptr(s).to_string_lossy().into_owned()
}

type Host = dyn Fn(&str, &str) -> Result<String, String> + Send + Sync;

/// A loaded program. It can be shared between threads.
pub struct Program {
    raw: *mut RawProgram,
    host: Option<Box<Host>>,
}

// The library allows calls from several threads at once, and unloading takes
// the only reference.
unsafe impl Send for Program {}
unsafe impl Sync for Program {}

impl Drop for Program {
    fn drop(&mut self) {
        unsafe { factory_unload(self.raw) }
    }
}

unsafe extern "C" fn answer(context: *mut c_void, function: *const c_char, arguments: *const c_char, reply: *mut RawReply) {
    let host = &*(context as *const Box<Host>);
    let r = catch_unwind(AssertUnwindSafe(|| host(&text(function), &text(arguments))))
        .unwrap_or_else(|_| Err("the host panicked".to_string()));
    match r.and_then(|json| CString::new(json).map_err(|e| e.to_string())) {
        Ok(json) => factory_reply_ok(reply, json.as_ptr()),
        Err(message) => {
            let message = CString::new(message.replace('\0', " ")).unwrap_or_default();
            factory_reply_error(reply, message.as_ptr())
        }
    }
}

impl Program {
    fn wrap(raw: *mut RawProgram) -> Result<Program, Error> {
        let p = Program { raw, host: None };
        if unsafe { factory_ok(raw) } == 0 {
            return Err(Error::Program(unsafe { text(factory_diagnostics(raw)) }));
        }
        Ok(p)
    }

    /// Load a program from a file.
    pub fn load(path: &str) -> Result<Program, Error> {
        let path = c_text(path)?;
        Self::wrap(unsafe { factory_load_file(path.as_ptr()) })
    }

    /// Load from text. `modules` is a JSON object from import paths to texts.
    pub fn from_text(name: &str, source: &str, modules: &str) -> Result<Program, Error> {
        let (name, source, modules) = (c_text(name)?, c_text(source)?, c_text(modules)?);
        Self::wrap(unsafe { factory_load_text(name.as_ptr(), source.as_ptr(), modules.as_ptr()) })
    }

    /// Provide the foreign functions of the program. The closure gets the name
    /// and a JSON object of the arguments, and answers with JSON or a message.
    pub fn set_host(&mut self, host: impl Fn(&str, &str) -> Result<String, String> + Send + Sync + 'static) {
        self.host = Some(Box::new(host));
    }

    /// Call a function. The answer has `result`, `stdout`, `stderr`, `effects` and `steps`.
    pub fn call(&self, function: &str, arguments: &str, options: &str) -> Result<String, Error> {
        let (function, arguments, options) = (c_text(function)?, c_text(arguments)?, c_text(options)?);
        let (callback, context) = match &self.host {
            Some(host) => (Some(answer as Callback), host as *const Box<Host> as *mut c_void),
            None => (None, std::ptr::null_mut()),
        };
        let r = unsafe { factory_call_with(self.raw, function.as_ptr(), arguments.as_ptr(), options.as_ptr(), callback, context) };
        let answer = unsafe { text(r) };
        unsafe { factory_free(r) };
        if answer.starts_with(r#"{"ok":true"#) {
            Ok(answer)
        } else {
            Err(Error::Call(answer))
        }
    }

    /// JSON Schemas of the functions that can be called.
    pub fn schema(&self) -> String {
        unsafe { text(factory_schema(self.raw)) }
    }
}

/// The version of the language.
pub fn version() -> String {
    unsafe { text(factory_version()) }
}
