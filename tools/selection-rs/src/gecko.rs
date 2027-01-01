//! Gecko (L1 package-fork / L2 source-fork) content adapter.
//!
//! Gecko already owns the real DOM inside the content process, so the native
//! browser UI does not mirror the page into [`crate::dom::Document`]. Instead
//! it forwards coordinates into the content document through Marionette
//! (`eval_content`) and consumes a compact **line protocol**:
//!
//! ```text
//! ok=1
//! target=text|editable|link|image|user_select_none|none
//! editable=input|textarea|contenteditable
//! href=https://...
//! image_src=https://...        image_alt=...
//! selectable=1
//! pos=<utf16 caret offset>      word=<start>,<end>
//! frame_depth=<n>               (0 = top document, 1+ = same-origin iframe)
//! ```
//!
//! and for selection snapshots:
//!
//! ```text
//! ok=1
//! has_selection=1
//! text=<escaped selected text>
//! editable=textarea
//! rect=<x>,<y>,<w>,<h>          (page CSS px, top content viewport, repeatable)
//! ```
//!
//! Coordinates: every script takes **page CSS coordinates** (the coordinate
//! system of `elementFromPoint`/`getBoundingClientRect` in the top content
//! document, i.e. scroll already applied). Use [`screen_to_page_css`] to map
//! a touch point and [`page_css_rect_to_screen`] to map returned rects back
//! into the native overlay space (zoom, rotation and chrome offset applied by
//! [`Viewport`]).
//!
//! **Clipboard security:** none of the generated scripts reads
//! `navigator.clipboard` or the system clipboard. Copy/Cut read the selection
//! text and store it through the native [`crate::clipboard::ClipboardService`]
//! (the OS store). Paste sanitises the OS clipboard text in Rust and passes
//! it as a literal argument to [`js_replace_selection`] only after the user
//! tapped Paste (or pressed the paste shortcut).
//!
//! Cross-origin iframes: content scripts cannot inspect another origin's
//! document; `probePoint` stops at the `<iframe>` element (target `none` /
//! `image` context on the frame). L2 can extend this with
//! `marionette:switchToFrame` + frame-relative coordinates.

use crate::geom::{Point, Rect};
use crate::viewport::Viewport;

/// Primary gesture target resolved in the Gecko content document.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum GeckoTarget {
    Text,
    Editable,
    Link,
    Image,
    UserSelectNone,
    None,
}

/// Editable control type under the finger.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum GeckoEditable {
    Input,
    Textarea,
    ContentEditable,
}

impl GeckoEditable {
    pub fn parse(s: &str) -> Option<Self> {
        match s {
            "input" => Some(GeckoEditable::Input),
            "textarea" => Some(GeckoEditable::Textarea),
            "contenteditable" => Some(GeckoEditable::ContentEditable),
            _ => None,
        }
    }

    pub fn as_str(self) -> &'static str {
        match self {
            GeckoEditable::Input => "input",
            GeckoEditable::Textarea => "textarea",
            GeckoEditable::ContentEditable => "contenteditable",
        }
    }
}

/// Parsed reply of [`js_hit_test`].
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct GeckoHit {
    pub target: GeckoTarget,
    pub editable: Option<GeckoEditable>,
    pub href: Option<String>,
    pub image_src: Option<String>,
    pub image_alt: Option<String>,
    pub selectable: bool,
    /// Caret offset in UTF-16 code units inside the text node under the point.
    pub pos: Option<usize>,
    /// Word bounds (UTF-16 code units) around `pos`, absent on whitespace.
    pub word: Option<(usize, usize)>,
    pub frame_depth: u32,
}

impl GeckoHit {
    pub fn is_text(&self) -> bool {
        self.target == GeckoTarget::Text
    }

    pub fn is_editable(&self) -> bool {
        self.target == GeckoTarget::Editable
    }

    pub fn is_link(&self) -> bool {
        self.target == GeckoTarget::Link
    }

    pub fn is_image(&self) -> bool {
        self.target == GeckoTarget::Image
    }

    /// Context menu switch to text selection is possible when a word was
    /// resolved (link with text, or plain text).
    pub fn can_select_text(&self) -> bool {
        self.word.is_some() && self.selectable
    }
}

/// One line box of the current selection in page CSS pixels.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct GeckoRect {
    pub x: f32,
    pub y: f32,
    pub w: f32,
    pub h: f32,
}

impl GeckoRect {
    pub fn new(x: f32, y: f32, w: f32, h: f32) -> Self {
        GeckoRect { x, y, w, h }
    }
}

/// Parsed reply of [`js_selection_info`].
#[derive(Clone, Debug, Default, PartialEq)]
pub struct GeckoSelectionInfo {
    pub has_selection: bool,
    pub text: String,
    pub editable: Option<GeckoEditable>,
    pub rects: Vec<GeckoRect>,
}

// ---------------------------------------------------------------------------
// Coordinate helpers
// ---------------------------------------------------------------------------

/// Map a native screen (touch) point to page CSS coordinates for the content
/// scripts (document space minus viewport scroll).
pub fn screen_to_page_css(viewport: &Viewport, screen: Point) -> Point {
    let doc = viewport.screen_to_doc(screen);
    Point::new(doc.x - viewport.scroll.x, doc.y - viewport.scroll.y)
}

/// Map a page CSS pixel value (as returned by Gecko for the current scroll
/// position) to document space (scroll added back).
pub fn page_css_point_to_doc(viewport: &Viewport, page: Point) -> Point {
    Point::new(page.x + viewport.scroll.x, page.y + viewport.scroll.y)
}

/// Map a Gecko selection rect (page CSS px) into screen pixels, applying the
/// viewport's chrome offset, scroll, page zoom and rotation.
pub fn page_css_rect_to_screen(viewport: &Viewport, r: GeckoRect) -> Rect {
    let doc = Rect::new(
        r.x + viewport.scroll.x,
        r.y + viewport.scroll.y,
        r.w,
        r.h,
    );
    viewport.doc_to_screen_rect(doc)
}

// ---------------------------------------------------------------------------
// Line-protocol parsing
// ---------------------------------------------------------------------------

fn unescape_field(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    let mut it = s.chars();
    while let Some(c) = it.next() {
        if c != '\\' {
            out.push(c);
            continue;
        }
        match it.next() {
            Some('n') => out.push('\n'),
            Some('r') => out.push('\r'),
            Some('\\') => out.push('\\'),
            Some('=') => out.push('='),
            Some(other) => {
                out.push('\\');
                out.push(other);
            }
            None => out.push('\\'),
        }
    }
    out
}

fn parse_kv(body: &str) -> Vec<(String, String)> {
    let mut out = Vec::new();
    for line in body.lines() {
        let line = line.trim_end_matches('\r');
        let Some((k, v)) = line.split_once('=') else { continue };
        out.push((k.trim().to_string(), unescape_field(v)));
    }
    out
}

/// Parse the reply of [`js_hit_test`].
pub fn parse_hit(body: &str) -> Option<GeckoHit> {
    let kv = parse_kv(body);
    let get = |key: &str| -> Option<&str> {
        kv.iter().find(|(k, _)| k == key).map(|(_, v)| v.as_str())
    };
    if get("ok") != Some("1") {
        return None;
    }
    let target = match get("target").unwrap_or("none") {
        "text" => GeckoTarget::Text,
        "editable" => GeckoTarget::Editable,
        "link" => GeckoTarget::Link,
        "image" => GeckoTarget::Image,
        "user_select_none" => GeckoTarget::UserSelectNone,
        _ => GeckoTarget::None,
    };
    let editable = get("editable").and_then(GeckoEditable::parse);
    let href = get("href").filter(|s| !s.is_empty()).map(str::to_string);
    let image_src = get("image_src").filter(|s| !s.is_empty()).map(str::to_string);
    let image_alt = get("image_alt").map(str::to_string);
    let selectable = get("selectable") != Some("0");
    let pos = get("pos").and_then(|s| s.parse::<usize>().ok());
    let word = get("word").and_then(|s| {
        let (a, b) = s.split_once(',')?;
        let a = a.trim().parse::<usize>().ok()?;
        let b = b.trim().parse::<usize>().ok()?;
        if b > a { Some((a, b)) } else { None }
    });
    let frame_depth = get("frame_depth").and_then(|s| s.parse().ok()).unwrap_or(0);
    Some(GeckoHit {
        target,
        editable,
        href,
        image_src,
        image_alt,
        selectable,
        pos,
        word,
        frame_depth,
    })
}

/// Parse the reply of [`js_selection_info`] / [`js_select_word`] /
/// [`js_select_extend`] / [`js_select_all`].
pub fn parse_selection_info(body: &str) -> Option<GeckoSelectionInfo> {
    let kv = parse_kv(body);
    let get = |key: &str| -> Option<&str> {
        kv.iter().find(|(k, _)| k == key).map(|(_, v)| v.as_str())
    };
    if get("ok") != Some("1") {
        return None;
    }
    let has_selection = get("has_selection") == Some("1");
    let text = get("text").unwrap_or("").to_string();
    let editable = get("editable").and_then(GeckoEditable::parse);
    let mut rects = Vec::new();
    for (k, v) in &kv {
        if k != "rect" {
            continue;
        }
        let parts: Vec<&str> = v.split(',').collect();
        if parts.len() != 4 {
            continue;
        }
        let vals: Option<Vec<f32>> = parts.iter().map(|p| p.trim().parse::<f32>().ok()).collect();
        if let Some(v) = vals {
            if v[2] > 0.0 && v[3] > 0.0 {
                rects.push(GeckoRect::new(v[0], v[1], v[2], v[3]));
            }
        }
    }
    Some(GeckoSelectionInfo { has_selection, text, editable, rects })
}

/// Parse the reply of [`js_replace_selection`]. Returns the inserted UTF-16
/// length reported by the page.
pub fn parse_replace_result(body: &str) -> Option<usize> {
    let kv = parse_kv(body);
    let get = |key: &str| -> Option<&str> {
        kv.iter().find(|(k, _)| k == key).map(|(_, v)| v.as_str())
    };
    if get("ok") != Some("1") {
        return None;
    }
    get("len").and_then(|s| s.parse().ok())
}

// ---------------------------------------------------------------------------
// JavaScript generation
// ---------------------------------------------------------------------------

/// Quote a Rust string as a JavaScript string literal safe to embed in a
/// script evaluated in the content process (also neutralises `</script>`,
/// U+2028/U+2029 and NUL).
pub fn js_string_literal(text: &str) -> String {
    let mut out = String::with_capacity(text.len() + 2);
    out.push('"');
    for c in text.chars() {
        match c {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            '\u{08}' => out.push_str("\\b"),
            '\u{0c}' => out.push_str("\\f"),
            '\u{2028}' => out.push_str("\\u2028"),
            '\u{2029}' => out.push_str("\\u2029"),
            '<' => out.push_str("\\u003c"),
            '>' => out.push_str("\\u003e"),
            c if (c as u32) < 0x20 || c == '\u{7f}' => {
                out.push_str(&format!("\\u{:04x}", c as u32));
            }
            c => out.push(c),
        }
    }
    out.push('"');
    out
}

fn js_num(v: f32) -> String {
    if v.is_finite() {
        format!("{}", v)
    } else {
        "0".to_string()
    }
}

/// Shared helpers injected at the top of every generated IIFE: field
/// escaping, same-origin iframe-aware point probing, editable/user-select
/// detection, Unicode word bounds and selection snapshot formatting.
const JS_COMMON: &str = r#"
  const esc = (v) => String(v == null ? '' : v)
    .replace(/\\/g, '\\\\').replace(/\r/g, '\\r').replace(/\n/g, '\\n').replace(/=/g, '\\=');
  const WORD_RE = /[\p{L}\p{N}\p{M}_]/u;
  const EDIT_RE = /^(text|search|url|tel|email|password|number)$/i;
  function isTextControl(el) {
    return !!el && (el.tagName === 'TEXTAREA' || (el.tagName === 'INPUT' && EDIT_RE.test(el.type || 'text')));
  }
  function editableKind(el) {
    if (!el) return '';
    if (el.tagName === 'TEXTAREA') return 'textarea';
    if (el.tagName === 'INPUT') return 'input';
    if (el.isContentEditable) return 'contenteditable';
    return '';
  }
  function editableHost(el) {
    if (!el) return null;
    if (editableKind(el)) return el;
    const h = el.closest ? el.closest('textarea, input, [contenteditable]') : null;
    return h && editableKind(h) ? h : null;
  }
  function isSelectable(el) {
    let n = el;
    while (n && n.nodeType === 1) {
      let cs = null;
      try { cs = getComputedStyle(n); } catch (e) {}
      if (cs && (cs.userSelect || cs.webkitUserSelect || '') === 'none') return false;
      n = n.parentElement;
    }
    return true;
  }
  function probePoint(x, y) {
    let best = null;
    function walk(doc, ox, oy, depth) {
      let el = null;
      try { el = doc.elementFromPoint(x - ox, y - oy); } catch (e) { return false; }
      if (!el) return false;
      if ((el.tagName === 'IFRAME' || el.tagName === 'FRAME') && depth < 4) {
        let cd = null;
        try { cd = el.contentDocument || (el.contentWindow && el.contentWindow.document); } catch (e) {}
        if (cd) {
          const r = el.getBoundingClientRect();
          const cx = ox + r.left + (el.clientLeft || 0);
          const cy = oy + r.top + (el.clientTop || 0);
          if (walk(cd, cx, cy, depth + 1)) return true;
        }
      }
      best = { el: el, doc: doc, x: x - ox, y: y - oy, depth: depth };
      return true;
    }
    walk(document, 0, 0, 0);
    return best;
  }
  function caretInPoint(p) {
    if (!p || !p.doc) return null;
    try {
      if (p.doc.caretPositionFromPoint) {
        const c = p.doc.caretPositionFromPoint(p.x, p.y);
        if (c) return { node: c.offsetNode, offset: c.offset };
      }
      if (p.doc.caretRangeFromPoint) {
        const r = p.doc.caretRangeFromPoint(p.x, p.y);
        if (r) return { node: r.startContainer, offset: r.startOffset };
      }
    } catch (e) {}
    return null;
  }
  function wordBounds(text, off) {
    const s = String(text || '');
    let u16 = Math.max(0, Math.min(off, s.length));
    if (u16 > 0 && u16 < s.length) {
      const prev = s.charCodeAt(u16 - 1);
      if (prev >= 0xDC00 && prev <= 0xDFFF) u16 -= 1;
    }
    const cps = Array.from(s);
    const cp = Array.from(s.slice(0, u16)).length;
    if (cp >= cps.length) {
      if (cp === 0) return null;
      const last = cps[cp - 1];
      if (!WORD_RE.test(last)) return null;
      let a = cp - 1, b = cp;
      while (a > 0 && WORD_RE.test(cps[a - 1])) a--;
      const st = cps.slice(0, a).join('').length;
      return [st, cps.slice(0, b).join('').length];
    }
    if (!WORD_RE.test(cps[cp])) return null;
    let a = cp, b = cp + 1;
    while (a > 0 && WORD_RE.test(cps[a - 1])) a--;
    while (b < cps.length && WORD_RE.test(cps[b])) b++;
    const st = cps.slice(0, a).join('').length;
    return [st, cps.slice(0, b).join('').length];
  }
  function fieldCaretOffset(el, x) {
    const v = String(el.value || '');
    let cs = null;
    try { cs = getComputedStyle(el); } catch (e) {}
    const r = el.getBoundingClientRect();
    const padL = cs ? (parseFloat(cs.paddingLeft) || 0) : 0;
    const tx = x - r.left - padL + (el.scrollLeft || 0);
    let ctx = null;
    try {
      const cv = document.createElement('canvas');
      ctx = cv.getContext('2d');
      if (ctx && cs) ctx.font = cs.font || (cs.fontStyle + ' ' + cs.fontWeight + ' ' + cs.fontSize + ' ' + cs.fontFamily);
    } catch (e) {}
    if (!ctx) return v.length;
    let acc = 0, best = 0, bestD = Math.abs(tx);
    for (let i = 0; i < v.length; i++) {
      acc += ctx.measureText(v[i]).width;
      const d = Math.abs(acc - tx);
      if (d < bestD) { bestD = d; best = i + 1; }
    }
    return best;
  }
  function fieldSelectionRects(el) {
    const v = String(el.value || '');
    const a = el.selectionStart || 0, b = el.selectionEnd || 0;
    const r = el.getBoundingClientRect();
    let cs = null;
    try { cs = getComputedStyle(el); } catch (e) {}
    const padL = cs ? (parseFloat(cs.paddingLeft) || 0) : 0;
    const padT = cs ? (parseFloat(cs.paddingTop) || 0) : 0;
    const fs = cs ? (parseFloat(cs.fontSize) || 16) : 16;
    let x1 = r.left + padL - (el.scrollLeft || 0);
    let w = 0;
    try {
      const cv = document.createElement('canvas');
      const ctx = cv.getContext('2d');
      if (ctx && cs) {
        ctx.font = cs.font || (cs.fontStyle + ' ' + cs.fontWeight + ' ' + cs.fontSize + ' ' + cs.fontFamily);
        x1 += ctx.measureText(v.slice(0, a)).width;
        w = ctx.measureText(v.slice(a, b)).width;
      }
    } catch (e) {}
    if (!(w > 0)) w = 1;
    const h = cs && cs.lineHeight && cs.lineHeight !== 'normal' ? (parseFloat(cs.lineHeight) || fs * 1.2) : fs * 1.2;
    return [[x1, r.top + padT, w, h]];
  }
  function frameOffsets(doc) {
    let ox = 0, oy = 0;
    try {
      let w = doc.defaultView;
      let guard = 0;
      while (w && w.frameElement && guard++ < 8) {
        const fe = w.frameElement;
        const r = fe.getBoundingClientRect();
        ox += r.left + (fe.clientLeft || 0);
        oy += r.top + (fe.clientTop || 0);
        w = fe.ownerDocument.defaultView;
      }
    } catch (e) {}
    return [ox, oy];
  }
  function selectionInfo() {
    const out = ['ok=1'];
    let ed = document.activeElement;
    if (ed && isTextControl(ed) && (ed.selectionEnd || 0) > (ed.selectionStart || 0)) {
      const v = String(ed.value || '');
      const a = ed.selectionStart || 0, b = ed.selectionEnd || 0;
      out.push('has_selection=1');
      out.push('text=' + esc(v.slice(a, b)));
      out.push('editable=' + editableKind(ed));
      for (const r of fieldSelectionRects(ed)) {
        out.push('rect=' + r[0].toFixed(2) + ',' + r[1].toFixed(2) + ',' + r[2].toFixed(2) + ',' + r[3].toFixed(2));
      }
      return out.join('\n');
    }
    const sel = window.getSelection();
    if (!sel || sel.rangeCount === 0 || sel.isCollapsed) {
      out.push('has_selection=0');
      out.push('text=');
      if (ed && isTextControl(ed)) out.push('editable=' + editableKind(ed));
      else if (ed && editableKind(ed)) out.push('editable=' + editableKind(ed));
      return out.join('\n');
    }
    const range = sel.getRangeAt(0);
    out.push('has_selection=1');
    out.push('text=' + esc(sel.toString()));
    let node = range.startContainer;
    let anchorEl = node.nodeType === 1 ? node : node.parentElement;
    const host = editableHost(anchorEl);
    if (host) out.push('editable=' + editableKind(host));
    const off = frameOffsets(range.startContainer.ownerDocument);
    try {
      for (const r of range.getClientRects()) {
        if (r.width > 0.5 && r.height > 0.5) {
          out.push('rect=' + (r.left + off[0]).toFixed(2) + ',' + (r.top + off[1]).toFixed(2) + ',' + r.width.toFixed(2) + ',' + r.height.toFixed(2));
        }
      }
    } catch (e) {}
    return out.join('\n');
  }
"#;

fn wrap_iife(prelude: &str, body: &str) -> String {
    format!("(() => {{\n{}\n{}\n}})()", prelude, body)
}

/// Build the hit-test script for a page CSS point. The reply is parsed with
/// [`parse_hit`].
pub fn js_hit_test(x: f32, y: f32) -> String {
    let prelude = format!("const X = {}, Y = {};", js_num(x), js_num(y));
    let body = format!(
        r#"{common}
  const out = ['ok=1'];
  const p = probePoint(X, Y);
  if (!p) {{ out.push('target=none'); out.push('selectable=1'); return out.join('\n'); }}
  const el = p.el;
  const link = el.closest ? el.closest('a[href]') : null;
  const img = el.tagName === 'IMG' ? el : null;
  const host = editableHost(el);
  const selectable = isSelectable(el);
  let target = 'none';
  if (host) target = 'editable';
  else if (!selectable) target = 'user_select_none';
  else if (link) target = 'link';
  else if (img) target = 'image';
  const caret = caretInPoint(p);
  if (!host && target === 'none' && caret && caret.node && caret.node.nodeType === 3) target = 'text';
  out.push('target=' + target);
  out.push('selectable=' + (selectable ? '1' : '0'));
  out.push('frame_depth=' + p.depth);
  if (host) out.push('editable=' + editableKind(host));
  if (link) out.push('href=' + esc(link.href || link.getAttribute('href') || ''));
  if (img) {{
    out.push('image_src=' + esc(img.currentSrc || img.src || ''));
    out.push('image_alt=' + esc(img.getAttribute('alt') || ''));
  }}
  if (host && isTextControl(host)) {{
    const off = fieldCaretOffset(host, p.x);
    out.push('pos=' + off);
    const wb = wordBounds(host.value || '', off);
    if (wb) out.push('word=' + wb[0] + ',' + wb[1]);
  }} else if (caret && caret.node && caret.node.nodeType === 3 && selectable) {{
    out.push('pos=' + caret.offset);
    const wb = wordBounds(caret.node.nodeValue || '', caret.offset);
    if (wb) out.push('word=' + wb[0] + ',' + wb[1]);
  }}
  return out.join('\n');"#,
        common = JS_COMMON
    );
    wrap_iife(&prelude, &body)
}

/// Build the "select word at page CSS point" script (long press on text or
/// "Chọn văn bản" in a link context menu). Reply: [`parse_selection_info`].
pub fn js_select_word(x: f32, y: f32) -> String {
    let prelude = format!("const X = {}, Y = {};", js_num(x), js_num(y));
    let body = format!(
        r#"{common}
  const p = probePoint(X, Y);
  if (!p) return selectionInfo();
  const host = editableHost(p.el);
  if (host && isTextControl(host)) {{
    const off = fieldCaretOffset(host, p.x);
    const wb = wordBounds(host.value || '', off);
    if (wb) {{
      try {{
        host.focus();
        host.setSelectionRange(wb[0], wb[1]);
      }} catch (e) {{}}
    }}
    return selectionInfo();
  }}
  const caret = caretInPoint(p);
  if (!caret || !caret.node || caret.node.nodeType !== 3) return selectionInfo();
  const wb = wordBounds(caret.node.nodeValue || '', caret.offset);
  if (!wb) return selectionInfo();
  try {{
    const r = caret.node.ownerDocument.createRange();
    r.setStart(caret.node, wb[0]);
    r.setEnd(caret.node, wb[1]);
    const sel = caret.node.ownerDocument.defaultView.getSelection();
    sel.removeAllRanges();
    sel.addRange(r);
  }} catch (e) {{}}
  return selectionInfo();"#,
        common = JS_COMMON
    );
    wrap_iife(&prelude, &body)
}

/// Build the "extend selection to page CSS point" script (dragging a handle
/// or dragging after a long press). The anchor is the original long-press
/// point in page CSS coordinates; crossing the anchor is handled by
/// `Selection.setBaseAndExtent`.
pub fn js_select_extend(anchor: Point, x: f32, y: f32) -> String {
    let prelude = format!(
        "const AX = {}, AY = {}, X = {}, Y = {};",
        js_num(anchor.x),
        js_num(anchor.y),
        js_num(x),
        js_num(y)
    );
    let body = format!(
        r#"{common}
  function caretAt(x, y) {{
    const p = probePoint(x, y);
    if (!p) return null;
    const host = editableHost(p.el);
    if (host && isTextControl(host)) {{
      return {{ field: host, offset: fieldCaretOffset(host, x) }};
    }}
    const c = caretInPoint(p);
    if (c && c.node) return {{ node: c.node, offset: c.offset }};
    return null;
  }}
  const a = caretAt(AX, AY), b = caretAt(X, Y);
  if (!a || !b) return selectionInfo();
  if (a.field || b.field) {{
    const host = a.field || b.field;
    try {{
      host.focus();
      const lo = Math.min(a.field ? a.offset : 0, b.field ? b.offset : 0);
      const hi = Math.max(a.field ? a.offset : 0, b.field ? b.offset : 0);
      host.setSelectionRange(lo, hi, a.offset > b.offset ? 'backward' : 'forward');
    }} catch (e) {{}}
    return selectionInfo();
  }}
  try {{
    const w = a.node.ownerDocument.defaultView;
    const sel = w.getSelection();
    sel.setBaseAndExtent(a.node, a.offset, b.node, b.offset);
  }} catch (e) {{}}
  return selectionInfo();"#,
        common = JS_COMMON
    );
    wrap_iife(&prelude, &body)
}

/// Build the script that snapshots the current selection (rects in page CSS
/// px, text, editable kind). Reply: [`parse_selection_info`].
pub fn js_selection_info() -> String {
    wrap_iife("", &format!("{common}\n  return selectionInfo();", common = JS_COMMON))
}

/// Build the "select all" script. With `editable_only` the current editable
/// host is selected (textarea/input/contenteditable), otherwise the whole
/// document body. Reply: [`parse_selection_info`].
pub fn js_select_all(editable_only: bool) -> String {
    let flag = if editable_only { "true" } else { "false" };
    let prelude = format!("const EDITABLE_ONLY = {};", flag);
    let body = format!(
        r#"{common}
  const active = document.activeElement;
  const host = EDITABLE_ONLY ? (editableKind(active) ? active : editableHost(active)) : null;
  if (host) {{
    if (isTextControl(host)) {{
      try {{
        host.focus();
        host.setSelectionRange(0, String(host.value || '').length);
      }} catch (e) {{}}
      return selectionInfo();
    }}
  }}
  try {{
    if (host) {{
      const r = document.createRange();
      r.selectNodeContents(host);
      const sel = window.getSelection();
      sel.removeAllRanges();
      sel.addRange(r);
    }} else {{
      const sel = window.getSelection();
      sel.removeAllRanges();
      const r = document.createRange();
      r.selectNodeContents(document.body || document.documentElement);
      sel.addRange(r);
    }}
  }} catch (e) {{}}
  return selectionInfo();"#,
        common = JS_COMMON
    );
    wrap_iife(&prelude, &body)
}

/// Build the "replace the current selection with text" script used by Paste
/// (and by Cut after the native clipboard has stored the text). `text` must
/// already be sanitised by [`crate::clipboard::sanitize_paste`] and come from
/// an explicit user action — the page script never reads the clipboard.
pub fn js_replace_selection(text: &str) -> String {
    let lit = js_string_literal(text);
    let prelude = format!("const TEXT = {};", lit);
    let body = format!(
        "{}{}",
        JS_COMMON,
        r#"
  const out = ['ok=1'];
  const active = document.activeElement;
  const host = editableKind(active) ? active : editableHost(active);
  if (!host) { out.push('len=0'); return out.join('\n'); }
  let inserted = 0;
  if (isTextControl(host)) {
    try {
      host.focus();
      const a = host.selectionStart == null ? 0 : host.selectionStart;
      const b = host.selectionEnd == null ? a : host.selectionEnd;
      if (typeof host.setRangeText === 'function') {
        host.setRangeText(TEXT, a, b, 'end');
      } else {
        const v = String(host.value || '');
        host.value = v.slice(0, a) + TEXT + v.slice(b);
        host.selectionStart = host.selectionEnd = a + TEXT.length;
      }
      inserted = TEXT.length;
      try { host.dispatchEvent(new Event('input', { bubbles: true })); } catch (e) {}
    } catch (e) {}
  } else {
    try {
      host.focus();
      let done = false;
      if (host.ownerDocument.queryCommandSupported && host.ownerDocument.queryCommandSupported('insertText')) {
        done = host.ownerDocument.execCommand('insertText', false, TEXT);
      }
      if (!done) {
        const doc = host.ownerDocument;
        const sel = doc.defaultView.getSelection();
        if (sel && sel.rangeCount > 0) {
          const r = sel.getRangeAt(0);
          r.deleteContents();
          const tn = doc.createTextNode(TEXT);
          r.insertNode(tn);
          r.setStartAfter(tn);
          r.collapse(true);
          sel.removeAllRanges();
          sel.addRange(r);
        }
        try { host.dispatchEvent(new Event('input', { bubbles: true })); } catch (e) {}
      }
      inserted = TEXT.length;
    } catch (e) {}
  }
  out.push('len=' + inserted);
  return out.join('\n');
"#
    );
    wrap_iife(&prelude, &body)
}

/// Build the "remove the current selection" script used by Cut *after* the
/// native clipboard write succeeded. Returns [`parse_replace_result`].
pub fn js_delete_selection() -> String {
    js_replace_selection("")
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::viewport::Rotation;

    #[test]
    fn parse_hit_plain_text_with_vietnamese_word() {
        let reply = "ok=1\ntarget=text\nselectable=1\nframe_depth=0\npos=5\nword=4,9\n";
        let hit = parse_hit(reply).unwrap();
        assert_eq!(hit.target, GeckoTarget::Text);
        assert!(hit.is_text() && hit.can_select_text());
        assert_eq!(hit.pos, Some(5));
        assert_eq!(hit.word, Some((4, 9)));
        assert_eq!(hit.frame_depth, 0);
        assert!(hit.href.is_none());
    }

    #[test]
    fn parse_hit_link_image_editable_and_user_select_none() {
        let link = parse_hit(
            "ok=1\ntarget=link\nhref=https://example.com/a\\=b\nselectable=1\npos=2\nword=0,4\nimage_src=\n",
        )
        .unwrap();
        assert!(link.is_link());
        assert_eq!(link.href.as_deref(), Some("https://example.com/a=b"));
        assert!(link.can_select_text());

        let img = parse_hit(
            "ok=1\ntarget=image\nselectable=1\nimage_src=https://example.com/a.png\nimage_alt=Ảnh mẫu\n",
        )
        .unwrap();
        assert!(img.is_image());
        assert_eq!(img.image_src.as_deref(), Some("https://example.com/a.png"));
        assert_eq!(img.image_alt.as_deref(), Some("Ảnh mẫu"));
        assert!(!img.can_select_text());

        let ed = parse_hit("ok=1\ntarget=editable\neditable=textarea\nselectable=1\npos=4\nword=4,8\n")
            .unwrap();
        assert!(ed.is_editable());
        assert_eq!(ed.editable, Some(GeckoEditable::Textarea));

        let none = parse_hit("ok=1\ntarget=user_select_none\nselectable=0\n").unwrap();
        assert_eq!(none.target, GeckoTarget::UserSelectNone);
        assert!(!none.can_select_text());
        assert!(parse_hit("target=text").is_none());
    }

    #[test]
    fn parse_selection_info_rects_and_escaped_text() {
        let reply = "ok=1\nhas_selection=1\ntext=Dòng 1\\nDòng 2\\=x\neditable=contenteditable\nrect=10,20,100,30\nrect=10,50,60.5,30.25\nrect=0,0,0,0\n";
        let info = parse_selection_info(reply).unwrap();
        assert!(info.has_selection);
        assert_eq!(info.text, "Dòng 1\nDòng 2=x");
        assert_eq!(info.editable, Some(GeckoEditable::ContentEditable));
        assert_eq!(info.rects.len(), 2);
        assert_eq!(info.rects[0], GeckoRect::new(10.0, 20.0, 100.0, 30.0));
        assert_eq!(info.rects[1], GeckoRect::new(10.0, 50.0, 60.5, 30.25));

        let empty = parse_selection_info("ok=1\nhas_selection=0\ntext=\n").unwrap();
        assert!(!empty.has_selection);
        assert!(empty.text.is_empty() && empty.rects.is_empty());
    }

    #[test]
    fn parse_replace_result_and_js_string_literal_escaping() {
        assert_eq!(parse_replace_result("ok=1\nlen=12\n"), Some(12));
        assert_eq!(parse_replace_result("ok=0\n"), None);
        let lit = js_string_literal("a\"b\\c\n</script>\u{2028}ạ");
        assert!(lit.starts_with('"') && lit.ends_with('"'));
        assert!(!lit.contains("</script>"));
        assert!(!lit.contains('\n'));
        assert!(lit.contains("\\u2028"));
        assert!(lit.contains("ạ"));
    }

    #[test]
    fn scripts_embed_coordinates_and_never_touch_the_clipboard() {
        let hit = js_hit_test(175.5, 140.0);
        assert!(hit.contains("const X = 175.5, Y = 140;"));
        assert!(hit.contains("caretPositionFromPoint"));
        let sel = js_select_word(12.0, 34.0);
        assert!(sel.contains("setSelectionRange"));
        let ext = js_select_extend(Point::new(10.0, 20.0), 30.0, 40.0);
        assert!(ext.contains("setBaseAndExtent"));
        assert!(ext.contains("const AX = 10, AY = 20, X = 30, Y = 40;"));
        let repl = js_replace_selection("Chào bạn\nDòng 2");
        assert!(repl.contains("\\\"") == false);
        assert!(repl.contains("Chào bạn\\nDòng 2"));
        for s in [hit, sel, ext, js_selection_info(), js_select_all(true), js_select_all(false), repl, js_delete_selection()] {
            assert!(!s.contains("navigator.clipboard"), "script must not read clipboard: {s}");
            assert!(!s.contains("execCommand('paste')"));
            assert!(!s.contains("execCommand(\"paste\")"));
            assert!(s.starts_with("(() => {") && s.ends_with("})()"));
        }
    }

    #[test]
    fn coordinate_conversion_applies_scroll_zoom_rotation() {
        let v = Viewport::new(Rect::new(0.0, 132.0, 1080.0, 1000.0))
            .with_scale(1.5)
            .with_rotation(Rotation::Deg90)
            .with_scroll(20.0, 10.0);
        let screen = v.doc_to_screen(Point::new(125.0, 80.0));
        let css = screen_to_page_css(&v, screen);
        // page CSS = document - scroll = (125-20, 80-10)
        assert!((css.x - 105.0).abs() < 0.01 && (css.y - 70.0).abs() < 0.01, "css={:?}", css);
        let doc = page_css_point_to_doc(&v, css);
        assert!((doc.x - 125.0).abs() < 0.01 && (doc.y - 80.0).abs() < 0.01);
        // A Gecko rect in page CSS px maps to the same screen rect as the
        // equivalent document rect through the viewport.
        let gr = GeckoRect::new(105.0, 70.0, 120.0, 60.0);
        let screen_rect = page_css_rect_to_screen(&v, gr);
        let doc_rect = Rect::new(125.0, 80.0, 120.0, 60.0);
        let expected = v.doc_to_screen_rect(doc_rect);
        assert!((screen_rect.x - expected.x).abs() < 0.01);
        assert!((screen_rect.y - expected.y).abs() < 0.01);
        assert!((screen_rect.w - expected.w).abs() < 0.01);
        assert!((screen_rect.h - expected.h).abs() < 0.01);
    }
}
