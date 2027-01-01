//! Stable C ABI for the launcher and the Nova shell (see docs/browser-rs/API.md).
//! The C side only sees opaque pointers and plain integers, never engine
//! internals. Each render is one synchronous call: fetch, run scripts, lay
//! out, rasterize, hand back an RGBA buffer the caller must release with
//! `nova_browser_free`.

use std::ffi::CStr;
use std::os::raw::{c_char, c_int};
use std::sync::OnceLock;

use tokio::runtime::Runtime;

use crate::browser::loader;
use crate::engine::html::Document;
use crate::engine::{layout, rendering};
use crate::network::http::Client;

static RT: OnceLock<Runtime> = OnceLock::new();

fn runtime() -> Option<&'static Runtime> {
    if let Some(rt) = RT.get() {
        return Some(rt);
    }
    let rt = Runtime::new().ok()?;
    let _ = RT.set(rt);
    RT.get()
}

/// Render `url` into an RGBA buffer `width` pixels wide.
///
/// Returns a pointer the caller frees with `nova_browser_free(ptr, w * h * 4)`,
/// or null on failure. `out_w`/`out_h` receive the frame size. `title` (may be
/// null) receives a NUL-terminated UTF-8 copy of the page title in a buffer of
/// `title_cap` bytes and must be freed with `nova_browser_free` as well.
///
/// # Safety
/// All pointers must be valid for the sizes given; the returned buffer is
/// owned by the caller.
#[no_mangle]
pub unsafe extern "C" fn nova_browser_render(
    url: *const c_char,
    width: c_int,
    out_w: *mut c_int,
    out_h: *mut c_int,
    title: *mut c_char,
    title_cap: c_int,
) -> *mut u8 {
    if url.is_null() || out_w.is_null() || out_h.is_null() {
        return std::ptr::null_mut();
    }
    let Ok(url) = CStr::from_ptr(url).to_str() else {
        return std::ptr::null_mut();
    };
    let Some(rt) = runtime() else {
        return std::ptr::null_mut();
    };
    let Ok(page) = rt.block_on(load(url)) else {
        return std::ptr::null_mut();
    };
    let w = width.clamp(320, 4096) as u32;
    let l = layout::block_layout(&page.doc, w as f32, 24.0);
    let h = (l.height.ceil() as u32).clamp(256, 20_000);
    let frame = rendering::rasterize(&l, w, h, [255, 255, 255, 255]);
    *out_w = w as c_int;
    *out_h = h as c_int;
    if !title.is_null() && title_cap > 0 {
        let t = page.doc.title().unwrap_or_default();
        let bytes = t.as_bytes();
        let n = bytes.len().min(title_cap as usize - 1);
        std::ptr::copy_nonoverlapping(bytes.as_ptr(), title as *mut u8, n);
        *title.add(n) = 0;
    }
    let rgba = frame.rgba().to_vec();
    let mut boxed = rgba.into_boxed_slice();
    let ptr = boxed.as_mut_ptr();
    std::mem::forget(boxed);
    ptr
}

/// Release a buffer returned by `nova_browser_render`.
///
/// # Safety
/// `ptr` must come from `nova_browser_render` and `len` must be its full byte
/// length (`w * h * 4`).
#[no_mangle]
pub unsafe extern "C" fn nova_browser_free(ptr: *mut u8, len: usize) {
    if ptr.is_null() {
        return;
    }
    drop(Vec::from_raw_parts(ptr, len, len));
}

/// Core version string, for the shell's about screen.
#[no_mangle]
pub extern "C" fn nova_browser_version() -> *const c_char {
    static VERSION: &str = concat!(env!("CARGO_PKG_VERSION"), "\0");
    VERSION.as_ptr() as *const c_char
}

struct Page {
    doc: Document,
}

async fn load(url: &str) -> Result<Page, String> {
    let client = Client::new().map_err(|e| e.to_string())?;
    let resp = client.get(url).await.map_err(|e| e.to_string())?;
    if !resp.is_ok() {
        return Err(format!("HTTP {}", resp.status));
    }
    let html = loader::inline_subresources(&client, &resp.text(), &resp.url).await;
    Ok(Page { doc: Document::parse_page(html.as_bytes(), resp.url.as_str()) })
}
