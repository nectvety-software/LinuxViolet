//! HTML parsing on top of html5ever (spec-compliant tokenizer + tree
//! builder). Produces a markup5ever_rcdom tree that the rest of the engine
//! walks.

use html5ever::tendril::TendrilSink;
use html5ever::{parse_document, ParseOpts};
use markup5ever_rcdom::{NodeData, RcDom};

pub struct Document {
    pub dom: RcDom,
}

impl Document {
    pub fn parse(bytes: &[u8]) -> Self {
        let dom = parse_document(RcDom::default(), ParseOpts::default())
            .from_utf8()
            .read_from(&mut &bytes[..])
            .unwrap_or_else(|_| parse_document(RcDom::default(), ParseOpts::default()).one(""));
        Self { dom }
    }

    /// Parse a fetched page and run its scripts (QuickJS via the JS bridge)
    /// before returning the document, so DOM mutations are reflected.
    pub fn parse_page(bytes: &[u8], url: &str) -> Self {
        let text = String::from_utf8_lossy(bytes).into_owned();
        let Some(page) = crate::engine::javascript::run_page_scripts(&text, url) else {
            return Self::parse(bytes);
        };
        // The JS mini-DOM does not keep <style> elements: put the document's
        // stylesheets back into the head before re-parsing.
        let styles = Self::parse(bytes).style_blocks();
        let html = if styles.is_empty() {
            page.html
        } else {
            match page.html.find("<head>") {
                Some(i) => {
                    let at = i + "<head>".len();
                    format!("{}{}{}", &page.html[..at], styles, &page.html[at..])
                }
                None => format!("<head>{styles}</head>{}", page.html),
            }
        };
        Self::parse(html.as_bytes())
    }

    /// Every `<style>` element of the document, ready to be inlined again.
    pub fn style_blocks(&self) -> String {
        let mut out = String::new();
        walk(&self.dom.document, &mut |node| {
            if let NodeData::Element { name, .. } = &node.data {
                if name.local.as_ref().eq_ignore_ascii_case("style") {
                    let mut css = String::new();
                    collect_text(node, &mut css);
                    if !css.trim().is_empty() {
                        out.push_str("<style>");
                        out.push_str(&css);
                        out.push_str("</style>");
                    }
                }
            }
        });
        out
    }

    /// Text content of the `<title>` element, if any.
    pub fn title(&self) -> Option<String> {
        let mut out = None;
        walk(&self.dom.document, &mut |node| {
            if out.is_some() {
                return;
            }
            if let NodeData::Element { name, .. } = &node.data {
                if name.local.as_ref().eq_ignore_ascii_case("title") {
                    let mut t = String::new();
                    collect_text(node, &mut t);
                    let t = t.trim().to_string();
                    if !t.is_empty() {
                        out = Some(t);
                    }
                }
            }
        });
        out
    }

    /// Visible text with simple block whitespace collapsing.
    pub fn text(&self) -> String {
        let mut out = String::new();
        collect_visible(&self.dom.document, &mut out);
        out.trim().to_string()
    }
}

/// Non-rendered elements whose subtrees never contribute visible text.
const HIDDEN: [&str; 4] = ["script", "style", "noscript", "template"];

fn collect_visible(node: &markup5ever_rcdom::Handle, out: &mut String) {
    match &node.data {
        NodeData::Text { contents } => {
            let t = contents.borrow();
            let t = t.trim();
            if !t.is_empty() {
                if !out.is_empty() && !out.ends_with(' ') {
                    out.push(' ');
                }
                out.push_str(t);
                out.push(' ');
            }
        }
        NodeData::Element { name, .. } => {
            let n = name.local.as_ref();
            if HIDDEN.iter().any(|h| h.eq_ignore_ascii_case(n)) {
                return;
            }
            if matches!(
                n,
                "p" | "div" | "br" | "li" | "tr" | "h1" | "h2" | "h3" | "h4" | "h5" | "h6"
                    | "section" | "article" | "header" | "footer" | "blockquote" | "pre"
            ) && !out.is_empty()
                && !out.ends_with('\n')
            {
                out.push('\n');
            }
        }
        _ => {}
    }
    let children: Vec<_> = node.children.borrow().clone();
    for child in children {
        collect_visible(&child, out);
    }
}

fn collect_text(node: &markup5ever_rcdom::Handle, out: &mut String) {
    if let NodeData::Text { contents } = &node.data {
        out.push_str(&contents.borrow());
    }
    for child in node.children.borrow().iter() {
        collect_text(child, out);
    }
}

/// Depth-first walk over every node of the tree.
pub fn walk(node: &markup5ever_rcdom::Handle, f: &mut dyn FnMut(&markup5ever_rcdom::Handle)) {
    f(node);
    let children: Vec<_> = node.children.borrow().clone();
    for child in children {
        walk(&child, f);
    }
}
