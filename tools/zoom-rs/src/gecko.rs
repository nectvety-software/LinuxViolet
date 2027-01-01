//! Gecko (L1 package-fork / L2 source-fork) zoom adapter.
//!
//! In Gecko the real page lives in the content process. The native browser
//! shell keeps the zoom model in [`ViewportZoom`] and talks to the engine
//! through Marionette `eval_content` using a compact **line protocol**:
//!
//! ```text
//! ok=1
//! meta=width=device-width, initial-scale=1
//! vv_scale=1.25                 (visualViewport.scale, pinch + page zoom)
//! vv_ox=120                     (visualViewport.pageLeft, doc CSS px)
//! vv_oy=340                     (visualViewport.pageTop, doc CSS px)
//! vv_w=864                      (visualViewport.width)
//! vv_h=1450                     (visualViewport.height)
//! layout_w=1080                 (documentElement.clientWidth)
//! layout_h=1812                 (documentElement.clientHeight)
//! scroll_w=2160                 (documentElement.scrollWidth)
//! scroll_h=6400                 (documentElement.scrollHeight)
//! dpr=2.75                      (window.devicePixelRatio)
//! ```
//!
//! Division of responsibility:
//!
//! * **L2 (GeckoView / APZ):** the compositor already applies visual pinch
//!   zoom as a GPU transform and produces `visualViewport` values; the shell
//!   reads them with [`js_read_zoom_state`] and mirrors them through
//!   [`GeckoZoomState::sync_from_engine`]. Layout / page zoom is driven from
//!   the shell with [`js_apply_page_zoom`].
//! * **L1 (package fork, no APZ):** the shell owns the pinch transform and
//!   page zoom; [`js_apply_page_zoom`] is a content-side CSS `zoom` fallback
//!   for reflow, and [`js_force_enable_zoom`] rewrites the page's
//!   `<meta name="viewport">` when the accessibility **Force Enable Zoom** flag
//!   is on (strips `user-scalable`, `minimum-scale`, `maximum-scale` and
//!   restores the original content when the flag is turned off).
//!
//! The scripts never read the clipboard and never navigate; they only report
//! geometry and adjust the viewport meta / root zoom.

use crate::viewport_zoom::{MetaViewportPolicy, ViewportZoom};
use nova_selection::Point;

/// Zoom snapshot returned by the content script ([`js_read_zoom_state`]).
#[derive(Clone, Debug, PartialEq)]
pub struct GeckoZoomState {
    /// Raw `content` attribute of the first `<meta name="viewport">`.
    pub meta_viewport: String,
    /// `visualViewport.scale` (1.0 when the page is not zoomed).
    pub visual_scale: f32,
    /// `visualViewport.pageLeft` — document CSS x of the visible top-left.
    pub offset_x: f32,
    /// `visualViewport.pageTop` — document CSS y of the visible top-left.
    pub offset_y: f32,
    pub visual_width: f32,
    pub visual_height: f32,
    pub layout_width: f32,
    pub layout_height: f32,
    pub scroll_width: f32,
    pub scroll_height: f32,
    pub device_pixel_ratio: f32,
}

impl Default for GeckoZoomState {
    fn default() -> Self {
        GeckoZoomState {
            meta_viewport: String::new(),
            visual_scale: 1.0,
            offset_x: 0.0,
            offset_y: 0.0,
            visual_width: 0.0,
            visual_height: 0.0,
            layout_width: 0.0,
            layout_height: 0.0,
            scroll_width: 0.0,
            scroll_height: 0.0,
            device_pixel_ratio: 1.0,
        }
    }
}

impl GeckoZoomState {
    /// Parse the line protocol produced by [`js_read_zoom_state`]. Returns
    /// `None` when the body lacks `ok=1` or contains `ok=0`.
    pub fn parse(body: &str) -> Option<Self> {
        let mut s = GeckoZoomState::default();
        let mut ok = false;
        for line in body.lines() {
            let line = line.trim();
            if line.is_empty() {
                continue;
            }
            let Some((key, value)) = line.split_once('=') else {
                continue;
            };
            let value = value.trim();
            match key.trim() {
                "ok" => ok = value == "1",
                "meta" => s.meta_viewport = value.replace("\\n", " "),
                "vv_scale" => s.visual_scale = parse_positive(value).unwrap_or(1.0),
                "vv_ox" => s.offset_x = parse_finite(value).unwrap_or(0.0).max(0.0),
                "vv_oy" => s.offset_y = parse_finite(value).unwrap_or(0.0).max(0.0),
                "vv_w" => s.visual_width = parse_positive(value).unwrap_or(0.0),
                "vv_h" => s.visual_height = parse_positive(value).unwrap_or(0.0),
                "layout_w" => s.layout_width = parse_positive(value).unwrap_or(0.0),
                "layout_h" => s.layout_height = parse_positive(value).unwrap_or(0.0),
                "scroll_w" => s.scroll_width = parse_positive(value).unwrap_or(0.0),
                "scroll_h" => s.scroll_height = parse_positive(value).unwrap_or(0.0),
                "dpr" => s.device_pixel_ratio = parse_positive(value).unwrap_or(1.0),
                _ => {}
            }
        }
        if ok {
            Some(s)
        } else {
            None
        }
    }

    /// `<meta name="viewport">` policy declared by the page (defaults to
    /// scalable 1.0 when the tag is absent).
    pub fn meta_policy(&self) -> MetaViewportPolicy {
        if self.meta_viewport.trim().is_empty() {
            MetaViewportPolicy::default()
        } else {
            MetaViewportPolicy::parse(&self.meta_viewport)
        }
    }

    /// Copy the engine's live values into the shell's [`ViewportZoom`].
    ///
    /// The engine's `scrollWidth/scrollHeight` are already in engine page CSS
    /// px (page zoom applied by Gecko), so `page_zoom` is reset to 1.0 here and
    /// the visible offset/scale map into `visual_scale` and `scroll`. Layout
    /// page zoom is tracked in [`crate::PageZoomMemory`] and re-applied with
    /// [`js_apply_page_zoom`].
    pub fn sync_from_engine(&self, zoom: &mut ViewportZoom) {
        zoom.page_zoom = 1.0;
        zoom.visual_scale = self.visual_scale.max(0.05);
        if self.scroll_width > 0.0 && self.scroll_height > 0.0 {
            zoom.content_size = nova_selection::Size::new(self.scroll_width, self.scroll_height);
        }
        zoom.overscroll = Point::ZERO;
        zoom.scroll = zoom.clamp_scroll(Point::new(self.offset_x, self.offset_y));
    }

    /// Visible document size in CSS px as reported by the engine.
    pub fn visible_size(&self) -> (f32, f32) {
        if self.visual_width > 0.0 && self.visual_height > 0.0 {
            (self.visual_width, self.visual_height)
        } else {
            (
                self.layout_width / self.visual_scale.max(0.05),
                self.layout_height / self.visual_scale.max(0.05),
            )
        }
    }
}

fn parse_finite(v: &str) -> Option<f32> {
    v.parse::<f32>().ok().filter(|f| f.is_finite())
}

fn parse_positive(v: &str) -> Option<f32> {
    parse_finite(v).filter(|f| *f > 0.0)
}

/// Escape arbitrary text as a JavaScript string literal (single-quoted).
pub fn js_string_literal(text: &str) -> String {
    let mut out = String::with_capacity(text.len() + 2);
    out.push('\'');
    for ch in text.chars() {
        match ch {
            '\\' => out.push_str("\\\\"),
            '\'' => out.push_str("\\'"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c if (c as u32) < 0x20 => {
                out.push_str(&format!("\\u{:04x}", c as u32));
            }
            c => out.push(c),
        }
    }
    out.push('\'');
    out
}

/// Format a finite f32 for embedding into a JS expression.
fn js_number(v: f32) -> String {
    if v.is_finite() {
        let s = format!("{}", v);
        if s == "-0" {
            "0".to_string()
        } else {
            s
        }
    } else {
        "0".to_string()
    }
}

/// Script: read the live visual viewport / layout geometry as the line
/// protocol parsed by [`GeckoZoomState::parse`].
pub fn js_read_zoom_state() -> String {
    "(function(){try{\
var ms=document.querySelectorAll('meta'),m=null,i;\
for(i=0;i<ms.length;i++){if((ms[i].getAttribute('name')||'').toLowerCase()==='viewport'){m=ms[i];break;}}\
var de=document.documentElement,vv=window.visualViewport;\
var w=window,sx=(typeof w.scrollX==='number')?w.scrollX:(w.pageXOffset||0),sy=(typeof w.scrollY==='number')?w.scrollY:(w.pageYOffset||0);\
return ['ok=1',\
'meta='+((m&&m.getAttribute('content'))||'').replace(/[\\r\\n]+/g,' '),\
'vv_scale='+(vv&&vv.scale?vv.scale:1),\
'vv_ox='+(vv&&typeof vv.pageLeft==='number'?vv.pageLeft:sx),\
'vv_oy='+(vv&&typeof vv.pageTop==='number'?vv.pageTop:sy),\
'vv_w='+(vv&&vv.width?vv.width:de.clientWidth),\
'vv_h='+(vv&&vv.height?vv.height:de.clientHeight),\
'layout_w='+de.clientWidth,\
'layout_h='+de.clientHeight,\
'scroll_w='+Math.max(de.scrollWidth,de.clientWidth),\
'scroll_h='+Math.max(de.scrollHeight,de.clientHeight),\
'dpr='+(window.devicePixelRatio||1)].join('\\n');\
}catch(e){return 'ok=0\\nerr='+(e&&e.message?e.message:e);}})()"
        .to_string()
}

/// Script: apply layout / page zoom (`1.0` removes the override). Uses the
/// CSS `zoom` property on the root element as the L1 content-side reflow
/// fallback; L2 hosts should use the engine's own page-zoom API instead.
pub fn js_apply_page_zoom(page_zoom: f32) -> String {
    let z = if page_zoom.is_finite() && page_zoom > 0.0 {
        page_zoom
    } else {
        1.0
    };
    format!(
        "(function(z){{try{{\
var de=document.documentElement;\
if(z===1){{de.style.removeProperty('zoom');}}else{{de.style.setProperty('zoom',String(z),'important');}}\
return 'ok=1\\npage_zoom='+z;\
}}catch(e){{return 'ok=0\\nerr='+(e&&e.message?e.message:e);}}}})({})",
        js_number(z)
    )
}

/// Script: reset page zoom to 100 %.
pub fn js_reset_page_zoom() -> String {
    "(function(){try{document.documentElement.style.removeProperty('zoom');return 'ok=1\\npage_zoom=1';}catch(e){return 'ok=0\\nerr='+(e&&e.message?e.message:e);}})()".to_string()
}

/// Script: rewrite `<meta name="viewport">` for the accessibility **Force
/// Enable Zoom** flag.
///
/// * `force = true` stores the original `content` in `data-nova-orig` (first
///   time only) and removes `user-scalable`, `minimum-scale` and
///   `maximum-scale` tokens so the full 0.5..4.0 range is allowed. A page
///   without a viewport meta gets `width=device-width, initial-scale=1`.
/// * `force = false` restores the original `content` when it was saved.
///
/// Returns `ok=1\nchanged=0|1`.
pub fn js_force_enable_zoom(force: bool) -> String {
    format!(
        "(function(force){{try{{\
var ms=document.querySelectorAll('meta'),m=null,i;\
for(i=0;i<ms.length;i++){{if((ms[i].getAttribute('name')||'').toLowerCase()==='viewport'){{m=ms[i];break;}}}}\
if(!m){{if(!force)return 'ok=1\\nchanged=0';\
m=document.createElement('meta');m.setAttribute('name','viewport');m.setAttribute('content','width=device-width, initial-scale=1');\
(document.head||document.documentElement).appendChild(m);return 'ok=1\\nchanged=1';}}\
var cur=m.getAttribute('content')||'',orig=m.getAttribute('data-nova-orig');\
if(orig===null){{m.setAttribute('data-nova-orig',cur);orig=cur;}}\
var next=cur;\
if(force){{var parts=orig.split(/[,;]/),keep=[];\
for(i=0;i<parts.length;i++){{var p=parts[i].trim();if(!p)continue;\
var k=p.split('=')[0].trim().toLowerCase();\
if(k==='user-scalable'||k==='minimum-scale'||k==='maximum-scale')continue;keep.push(p);}}\
next=keep.join(', ');}}\
else{{next=orig;}}\
if(next===cur)return 'ok=1\\nchanged=0';\
m.setAttribute('content',next);return 'ok=1\\nchanged=1';\
}}catch(e){{return 'ok=0\\nerr='+(e&&e.message?e.message:e);}}}})({})",
        if force { "true" } else { "false" }
    )
}

/// Script: ask the engine to scroll the layout viewport to a document CSS
/// point (clamped by the engine). Returns `ok=1\nx=..\ny=..`.
pub fn js_scroll_to(x: f32, y: f32) -> String {
    format!(
        "(function(x,y){{try{{window.scrollTo(x,y);\
return 'ok=1\\nx='+((typeof window.scrollX==='number')?window.scrollX:window.pageXOffset)+'\\ny='+((typeof window.scrollY==='number')?window.scrollY:window.pageYOffset);\
}}catch(e){{return 'ok=0\\nerr='+(e&&e.message?e.message:e);}}}})({}, {})",
        js_number(x.max(0.0)),
        js_number(y.max(0.0))
    )
}

#[cfg(test)]
mod tests {
    use super::*;
    use nova_selection::{Rect, Size};

    const SAMPLE: &str = "ok=1\nmeta=width=device-width, initial-scale=1, maximum-scale=1, user-scalable=no\nvv_scale=1.5\nvv_ox=120\nvv_oy=340\nvv_w=720\nvv_h=1208\nlayout_w=1080\nlayout_h=1812\nscroll_w=2160\nscroll_h=4800\ndpr=2.75\n";

    #[test]
    fn parse_full_state() {
        let s = GeckoZoomState::parse(SAMPLE).expect("ok state");
        assert!((s.visual_scale - 1.5).abs() < 1e-5);
        assert!((s.offset_x - 120.0).abs() < 1e-5);
        assert!((s.offset_y - 340.0).abs() < 1e-5);
        assert!((s.visual_width - 720.0).abs() < 1e-5);
        assert!((s.visual_height - 1208.0).abs() < 1e-5);
        assert!((s.layout_width - 1080.0).abs() < 1e-5);
        assert!((s.scroll_width - 2160.0).abs() < 1e-5);
        assert!((s.scroll_height - 4800.0).abs() < 1e-5);
        assert!((s.device_pixel_ratio - 2.75).abs() < 1e-5);
        let policy = s.meta_policy();
        assert!(!policy.user_scalable);
        assert_eq!(policy.maximum_scale, Some(1.0));
    }

    #[test]
    fn parse_rejects_error_and_defaults() {
        assert!(GeckoZoomState::parse("ok=0\nerr=boom").is_none());
        assert!(GeckoZoomState::parse("vv_scale=2").is_none());
        let empty = GeckoZoomState::parse("ok=1").unwrap();
        assert!((empty.visual_scale - 1.0).abs() < 1e-6);
        assert!(empty.meta_policy().user_scalable);
    }

    #[test]
    fn sync_from_engine_maps_offsets_and_clamps() {
        let s = GeckoZoomState::parse(SAMPLE).unwrap();
        let mut zoom = ViewportZoom::new(
            Rect::new(0.0, 228.0, 1080.0, 1812.0),
            Size::new(100.0, 100.0),
        );
        s.sync_from_engine(&mut zoom);
        assert!((zoom.page_zoom - 1.0).abs() < 1e-6);
        assert!((zoom.visual_scale - 1.5).abs() < 1e-6);
        assert!((zoom.content_size.w - 2160.0).abs() < 1e-6);
        assert!((zoom.content_size.h - 4800.0).abs() < 1e-6);
        // layout 1080 / 1.5 = 720 visible wide; max scroll x = 2160 - 720 = 1440.
        assert!((zoom.scroll.x - 120.0).abs() < 1e-4);
        assert!((zoom.scroll.y - 340.0).abs() < 1e-4);
        // Out-of-range offsets clamp to the scrollable range.
        let far = SAMPLE.replace("vv_ox=120", "vv_ox=99999").replace("vv_oy=340", "vv_oy=99999");
        let s2 = GeckoZoomState::parse(&far).unwrap();
        let mut z2 = zoom;
        s2.sync_from_engine(&mut z2);
        assert!((z2.scroll.x - 1440.0).abs() < 1e-3);
        assert!((z2.scroll.y - (4800.0 - 1208.0)).abs() < 1e-3);
    }

    #[test]
    fn scripts_embed_values_safely() {
        let read = js_read_zoom_state();
        assert!(read.contains("visualViewport"));
        assert!(read.contains("vv_scale="));
        let pz = js_apply_page_zoom(1.25);
        assert!(pz.contains(")(1.25)"));
        assert!(pz.contains("setProperty('zoom'"));
        let reset = js_reset_page_zoom();
        assert!(reset.contains("removeProperty('zoom')"));
        let on = js_force_enable_zoom(true);
        assert!(on.contains(")(true)"));
        assert!(on.contains("user-scalable"));
        assert!(on.contains("data-nova-orig"));
        let off = js_force_enable_zoom(false);
        assert!(off.contains(")(false)"));
        let scroll = js_scroll_to(-5.0, 250.5);
        assert!(scroll.contains(")(0, 250.5)"));
        // Non-finite values are neutralised.
        let bad = js_apply_page_zoom(f32::NAN);
        assert!(bad.contains(")(1)"));
        // Literal escaping for arbitrary text.
        assert_eq!(js_string_literal("a'b\\c\n"), "'a\\'b\\\\c\\n'");
    }
}
