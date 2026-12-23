//! C ABI for the shared selection + clipboard engine.
//!
//! `nova-selection` is the same engine the browser layer uses (Firefox-style
//! anchor/focus selection, word and paragraph expansion, single-use paste
//! grants). Native C apps such as NovaFiles keep their text in a plain UTF-8
//! buffer, so this module exposes the parts that work on caller-owned memory:
//! selection state, word/paragraph ranges, select-all, and copy/cut/paste
//! against the OS clipboard (`nova-clipboard.c` layout, honouring
//! `NOVA_STATE_DIR`).
//!
//! Every entry point is `extern "C"`, no panics cross the boundary, and offsets
//! are UTF-8 byte indexes that are always realigned onto char boundaries.

use std::os::raw::{c_char, c_int};
use std::slice;

use crate::clipboard::{sanitize_paste, ClipboardProvider, OsClipboard};
use crate::selection::word_bounds;

/// Opaque selection handle (`nvsel *`).
pub struct NvSel {
    anchor: usize,
    focus: usize,
    active: bool,
}

fn boundary_floor(text: &str, mut pos: usize) -> usize {
    if pos > text.len() {
        pos = text.len();
    }
    while pos > 0 && !text.is_char_boundary(pos) {
        pos -= 1;
    }
    pos
}

/// Build a `&str` from a caller buffer, clamping to the last char boundary.
unsafe fn text_ref<'a>(ptr: *const c_char, len: usize) -> Option<&'a str> {
    if ptr.is_null() {
        return if len == 0 { Some("") } else { None };
    }
    let bytes = slice::from_raw_parts(ptr as *const u8, len);
    match std::str::from_utf8(bytes) {
        Ok(s) => Some(s),
        Err(e) => {
            let valid = e.valid_up_to();
            std::str::from_utf8(&bytes[..valid]).ok()
        }
    }
}

unsafe fn write_out(out: *mut c_char, cap: usize, s: &str) -> c_int {
    if out.is_null() || cap == 0 {
        return 0;
    }
    let bytes = s.as_bytes();
    let n = bytes.len().min(cap - 1);
    let mut n = n;
    while n > 0 && !s.is_char_boundary(n) {
        n -= 1;
    }
    std::ptr::copy_nonoverlapping(bytes.as_ptr(), out as *mut u8, n);
    *out.add(n) = 0;
    n as c_int
}

/// Create a selection handle (caret at 0).
#[no_mangle]
pub extern "C" fn nvsel_new() -> *mut NvSel {
    Box::into_raw(Box::new(NvSel {
        anchor: 0,
        focus: 0,
        active: false,
    }))
}

/// Destroy a selection handle.
#[no_mangle]
pub unsafe extern "C" fn nvsel_free(sel: *mut NvSel) {
    if !sel.is_null() {
        drop(Box::from_raw(sel));
    }
}

/// Set the selection to `anchor..focus` (byte offsets, clamped).
#[no_mangle]
pub unsafe extern "C" fn nvsel_select(
    sel: *mut NvSel,
    text: *const c_char,
    len: usize,
    anchor: usize,
    focus: usize,
) -> c_int {
    let (Some(s), Some(t)) = (sel.as_mut(), text_ref(text, len)) else {
        return -1;
    };
    s.anchor = boundary_floor(t, anchor);
    s.focus = boundary_floor(t, focus);
    s.active = s.anchor != s.focus;
    0
}

/// Collapse the selection to a caret at `pos`.
#[no_mangle]
pub unsafe extern "C" fn nvsel_set_caret(
    sel: *mut NvSel,
    text: *const c_char,
    len: usize,
    pos: usize,
) -> c_int {
    nvsel_select(sel, text, len, pos, pos)
}

/// Select the whole buffer.
#[no_mangle]
pub unsafe extern "C" fn nvsel_select_all(sel: *mut NvSel, text: *const c_char, len: usize) -> c_int {
    let Some(t) = text_ref(text, len) else {
        return -1;
    };
    nvsel_select(sel, text, len, 0, t.len())
}

/// Expand to the word around `pos` (double-tap behaviour).
#[no_mangle]
pub unsafe extern "C" fn nvsel_select_word(
    sel: *mut NvSel,
    text: *const c_char,
    len: usize,
    pos: usize,
) -> c_int {
    let (Some(s), Some(t)) = (sel.as_mut(), text_ref(text, len)) else {
        return -1;
    };
    match word_bounds(t, boundary_floor(t, pos)) {
        Some((a, b)) => {
            s.anchor = a;
            s.focus = b;
            s.active = a != b;
            1
        }
        None => {
            s.anchor = pos.min(t.len());
            s.focus = s.anchor;
            s.active = false;
            0
        }
    }
}

/// Expand to the paragraph (line) around `pos` (triple-tap behaviour).
#[no_mangle]
pub unsafe extern "C" fn nvsel_select_paragraph(
    sel: *mut NvSel,
    text: *const c_char,
    len: usize,
    pos: usize,
) -> c_int {
    let (Some(s), Some(t)) = (sel.as_mut(), text_ref(text, len)) else {
        return -1;
    };
    let pos = boundary_floor(t, pos);
    let start = t[..pos].rfind('\n').map(|i| i + 1).unwrap_or(0);
    let end = t[pos..].find('\n').map(|i| pos + i).unwrap_or(t.len());
    s.anchor = start;
    s.focus = end;
    s.active = start != end;
    1
}

/// 1 when a non-empty range is selected.
#[no_mangle]
pub unsafe extern "C" fn nvsel_has_selection(sel: *const NvSel) -> c_int {
    match sel.as_ref() {
        Some(s) if s.active && s.anchor != s.focus => 1,
        _ => 0,
    }
}

/// Normalized selection range (`start` <= `end`). Returns 1 when there is one.
#[no_mangle]
pub unsafe extern "C" fn nvsel_range(
    sel: *const NvSel,
    start: *mut usize,
    end: *mut usize,
) -> c_int {
    let Some(s) = sel.as_ref() else { return 0 };
    if s.anchor == s.focus {
        return 0;
    }
    let (a, b) = if s.anchor < s.focus {
        (s.anchor, s.focus)
    } else {
        (s.focus, s.anchor)
    };
    if !start.is_null() {
        *start = a;
    }
    if !end.is_null() {
        *end = b;
    }
    1
}

/// Copy the selected text to the OS clipboard.
#[no_mangle]
pub unsafe extern "C" fn nvsel_copy(
    sel: *const NvSel,
    text: *const c_char,
    len: usize,
) -> c_int {
    let (Some(s), Some(t)) = (sel.as_ref(), text_ref(text, len)) else {
        return -1;
    };
    let (a, b) = if s.anchor <= s.focus {
        (s.anchor, s.focus)
    } else {
        (s.focus, s.anchor)
    };
    if a == b || b > t.len() {
        return 0;
    }
    let mut clip = OsClipboard::new();
    match clip.write_text(&t[a..b]) {
        Ok(()) => 1,
        Err(_) => -1,
    }
}

/// Copy the selection, then report the range the caller must delete.
#[no_mangle]
pub unsafe extern "C" fn nvsel_cut(
    sel: *const NvSel,
    text: *const c_char,
    len: usize,
    del_start: *mut usize,
    del_end: *mut usize,
) -> c_int {
    if nvsel_copy(sel, text, len) != 1 {
        return 0;
    }
    if nvsel_range(sel, del_start, del_end) != 1 {
        return 0;
    }
    1
}

/// 1 when the clipboard holds text (enables the Paste button).
#[no_mangle]
pub unsafe extern "C" fn nvsel_clip_has_text() -> c_int {
    let mut clip = OsClipboard::new();
    match clip.read_text() {
        Some(t) if !t.is_empty() => 1,
        _ => 0,
    }
}

/// Read the clipboard, sanitized for `multiline` fields, capped to `cap - 1`
/// bytes on a char boundary. Returns the byte count written (0 = nothing).
#[no_mangle]
pub unsafe extern "C" fn nvsel_paste(
    out: *mut c_char,
    cap: usize,
    multiline: c_int,
) -> c_int {
    if out.is_null() || cap == 0 {
        return 0;
    }
    let mut clip = OsClipboard::new();
    let Some(raw) = clip.read_text() else {
        return 0;
    };
    let clean = sanitize_paste(&raw, multiline != 0);
    if clean.is_empty() {
        return 0;
    }
    write_out(out, cap, &clean)
}

/// Byte offset of a UTF-8-safe caret moved `delta` characters from `pos`.
#[no_mangle]
pub unsafe extern "C" fn nvsel_move_caret(
    text: *const c_char,
    len: usize,
    pos: usize,
    delta: i32,
) -> c_int {
    let Some(t) = text_ref(text, len) else { return 0 };
    let mut at = boundary_floor(t, pos);
    if delta > 0 {
        for _ in 0..delta {
            if at >= t.len() {
                break;
            }
            let step = t[at..].chars().next().map(|c| c.len_utf8()).unwrap_or(1);
            at += step;
        }
    } else {
        for _ in 0..(-delta) {
            if at == 0 {
                break;
            }
            let step = t[..at].chars().next_back().map(|c| c.len_utf8()).unwrap_or(1);
            at -= step;
        }
    }
    at as c_int
}

/// Word bounds at `pos` without touching the selection state. Returns 1 on hit.
#[no_mangle]
pub unsafe extern "C" fn nvsel_word_bounds(
    text: *const c_char,
    len: usize,
    pos: usize,
    start: *mut usize,
    end: *mut usize,
) -> c_int {
    let Some(t) = text_ref(text, len) else { return 0 };
    match word_bounds(t, boundary_floor(t, pos)) {
        Some((a, b)) => {
            if !start.is_null() {
                *start = a;
            }
            if !end.is_null() {
                *end = b;
            }
            1
        }
        None => 0,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::ffi::CString;

    #[test]
    fn word_and_paragraph_offsets() {
        let text = CString::new("alpha beta\ngamma delta").unwrap();
        let p = text.as_ptr();
        let len = text.as_bytes().len();
        let sel = nvsel_new();
        unsafe {
            assert_eq!(nvsel_select_word(sel, p, len, 7), 1);
            let (mut a, mut b) = (0usize, 0usize);
            assert_eq!(nvsel_range(sel, &mut a, &mut b), 1);
            assert_eq!((a, b), (6, 10));
            assert_eq!(nvsel_select_paragraph(sel, p, len, 13), 1);
            assert_eq!(nvsel_range(sel, &mut a, &mut b), 1);
            assert_eq!((a, b), (11, 22));
            assert_eq!(nvsel_select_all(sel, p, len), 0);
            assert_eq!(nvsel_range(sel, &mut a, &mut b), 1);
            assert_eq!((a, b), (0, len));
            nvsel_free(sel);
        }
    }

    #[test]
    fn caret_moves_on_char_boundaries() {
        let text = CString::new("héllo").unwrap();
        let p = text.as_ptr();
        let len = text.as_bytes().len();
        unsafe {
            assert_eq!(nvsel_move_caret(p, len, 0, 1), 1);
            assert_eq!(nvsel_move_caret(p, len, 1, 1), 3);
            assert_eq!(nvsel_move_caret(p, len, 3, -1), 1);
            let (mut a, mut b) = (0usize, 0usize);
            assert_eq!(nvsel_word_bounds(p, len, 2, &mut a, &mut b), 1);
            assert_eq!((a, b), (0, 6));
        }
    }
}
