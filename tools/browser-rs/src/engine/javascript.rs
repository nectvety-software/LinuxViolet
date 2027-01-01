//! JavaScript bridge. Scripts run in the QuickJS-ng runtime vendored for the
//! legacy browser (`tools/browser/vendor/quickjs.c`) through the mini-DOM in
//! `tools/browser/js.c` (compiled by `build.rs`): the page HTML is loaded
//! into that DOM, inline and external-block scripts execute, and the live
//! DOM is serialized back to HTML for the Rust engine to lay out.

use std::ffi::{CStr, CString};
use std::sync::Mutex;
use std::os::raw::{c_char, c_int};

/// The C mini-DOM keeps one global document, so calls are serialized.
static JS_LOCK: Mutex<()> = Mutex::new(());

extern "C" {
    fn js_page_load(html: *const c_char, len: c_int, url: *const c_char) -> c_int;
    fn js_page_serialize(out: *mut c_char, cap: c_int) -> c_int;
    fn js_page_close();
}

/// `js_host_log` is called by the C side for `console.log` and script errors.
#[no_mangle]
pub extern "C" fn js_host_log(msg: *const c_char) {
    if msg.is_null() {
        return;
    }
    if let Ok(text) = unsafe { CStr::from_ptr(msg) }.to_str() {
        eprintln!("[js] {text}");
    }
}

/// `js_host_alert` is the UI's `alert()` hook; the headless core logs it.
#[no_mangle]
pub extern "C" fn js_host_alert(msg: *const c_char) {
    if msg.is_null() {
        return;
    }
    if let Ok(text) = unsafe { CStr::from_ptr(msg) }.to_str() {
        eprintln!("[js alert] {text}");
    }
}

/// Result of running the page's scripts.
pub struct PageScripts {
    /// Serialized DOM after scripts ran, ready to be re-parsed.
    pub html: String,
}

/// Run the document's scripts against the C mini-DOM. Returns `None` when the
/// page has no script or the runtime could not start, so callers keep the
/// statically parsed document.
pub fn run_page_scripts(html: &str, url: &str) -> Option<PageScripts> {
    if !html.contains("<script") {
        return None;
    }
    let _guard = JS_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let c_html = CString::new(html).ok()?;
    let c_url = CString::new(url).ok()?;
    let ran = unsafe { js_page_load(c_html.as_ptr(), html.len() as c_int, c_url.as_ptr()) };
    if ran == 0 {
        unsafe { js_page_close() };
        return None;
    }
    let mut out = vec![0u8; 8 * 1024 * 1024];
    let written = unsafe { js_page_serialize(out.as_mut_ptr() as *mut c_char, out.len() as c_int) };
    unsafe { js_page_close() };
    if written <= 0 {
        return None;
    }
    out.truncate(written as usize);
    let html = String::from_utf8_lossy(&out).into_owned();
    Some(PageScripts { html })
}
