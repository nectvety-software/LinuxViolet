//! Block/inline layout. Block elements stack top to bottom, their mixed
//! inline content is collected into wrapped text runs measured with the
//! bundled fonts; the Taffy-backed flex/grid pass is the next milestone.

use markup5ever_rcdom::{Handle, NodeData};

use crate::engine::css::{self, Rule, Style};
use crate::graphics::text::fonts;

#[derive(Debug, Clone)]
pub struct BoxItem {
    pub x: f32,
    pub y: f32,
    pub w: f32,
    pub h: f32,
    pub text: Option<String>,
    pub style: Style,
}

pub struct Layout {
    pub items: Vec<BoxItem>,
    pub width: f32,
    pub height: f32,
}

pub const DEFAULT_FONT_PX: f32 = 16.0;
pub const DEFAULT_LINE_H: f32 = 22.0;
pub const LINE_HEIGHT_RATIO: f32 = 1.35;
pub const BOX_GAP: f32 = 8.0;

/// Elements that never contribute visible content.
const HIDDEN: [&str; 6] = ["script", "style", "noscript", "template", "head", "title"];

const BLOCK: [&str; 26] = [
    "html", "body", "div", "p", "h1", "h2", "h3", "h4", "h5", "h6", "ul", "ol", "li", "table",
    "tr", "td", "th", "section", "article", "header", "footer", "main", "nav", "aside",
    "blockquote", "pre",
];

fn is_hidden(tag: &str) -> bool {
    HIDDEN.iter().any(|h| h.eq_ignore_ascii_case(tag))
}

fn is_block(tag: &str) -> bool {
    BLOCK.iter().any(|b| b.eq_ignore_ascii_case(tag))
}

struct Ctx {
    x: f32,
    y: f32,
    w: f32,
    items: Vec<BoxItem>,
    rules: Vec<Rule>,
}

impl Ctx {
    fn push_text(&mut self, text: &str, style: &Style) {
        let text = text.trim();
        if text.is_empty() {
            return;
        }
        if style.display == Some(crate::engine::css::Display::None) {
            return;
        }
        let font = style.font_size_px.unwrap_or(DEFAULT_FONT_PX);
        let line_h = font * LINE_HEIGHT_RATIO;
        let lines = fonts().wrap(text, font, style.bold, self.w);
        let h = lines.len().max(1) as f32 * line_h;
        self.items.push(BoxItem {
            x: self.x,
            y: self.y,
            w: self.w,
            h,
            text: Some(text.to_string()),
            style: style.clone(),
        });
        self.y += h + BOX_GAP;
    }
}

/// Stack block children top to bottom inside `viewport_w`.
pub fn block_layout(root: &crate::engine::html::Document, viewport_w: f32, margin: f32) -> Layout {
    let content_w = (viewport_w - 2.0 * margin).max(1.0);
    let rules = collect_stylesheets(&root.dom.document);
    let mut ctx = Ctx { x: margin, y: margin, w: content_w, items: Vec::new(), rules };
    let inherited = Style::default();
    walk_block(&root.dom.document, &inherited, &mut ctx);
    Layout { items: ctx.items, width: viewport_w, height: ctx.y + margin }
}

/// All `<style>` bodies of the document, parsed into selector rules.
fn collect_stylesheets(node: &Handle) -> Vec<Rule> {
    let mut rules = Vec::new();
    let mut stack = vec![node.clone()];
    while let Some(node) = stack.pop() {
        if let NodeData::Element { name, .. } = &node.data {
            if name.local.as_ref().eq_ignore_ascii_case("style") {
                let mut css_text = String::new();
                for child in node.children.borrow().iter() {
                    if let NodeData::Text { contents } = &child.data {
                        css_text.push_str(&contents.borrow());
                    }
                }
                for mut rule in css::parse_stylesheet(&css_text) {
                    rule.order += rules.len();
                    rules.push(rule);
                }
                continue;
            }
        }
        for child in node.children.borrow().iter() {
            stack.push(child.clone());
        }
    }
    rules
}

/// Browser default sizes for the handful of tags that need them.
fn ua_style(tag: &str) -> Style {
    let mut style = Style::default();
    match tag.to_ascii_lowercase().as_str() {
        "h1" => {
            style.font_size_px = Some(32.0);
            style.bold = true;
        }
        "h2" => {
            style.font_size_px = Some(24.0);
            style.bold = true;
        }
        "h3" => {
            style.font_size_px = Some(19.0);
            style.bold = true;
        }
        "h4" => {
            style.font_size_px = Some(16.0);
            style.bold = true;
        }
        "h5" => {
            style.font_size_px = Some(13.0);
            style.bold = true;
        }
        "h6" => {
            style.font_size_px = Some(11.0);
            style.bold = true;
        }
        "b" | "strong" | "th" => style.bold = true,
        "small" => style.font_size_px = Some(13.0),
        _ => {}
    }
    style
}

fn style_of(node: &Handle, inherited: &Style, rules: &[Rule]) -> Style {
    let mut style = inherited.clone();
    if let Some(tag) = crate::engine::dom::tag_name(node) {
        style.merge(&ua_style(&tag));
        let id = crate::engine::dom::attr(node, "id");
        let class = crate::engine::dom::attr(node, "class");
        style.merge(&css::matched_style(rules, &tag, id.as_deref(), class.as_deref()));
    }
    if let Some(decl) = crate::engine::dom::attr(node, "style") {
        style.merge(&css::parse_declarations(&decl));
    }
    style
}

/// Recurse into a node that starts a new block context.
fn walk_block(node: &Handle, inherited: &Style, ctx: &mut Ctx) {
    match &node.data {
        NodeData::Element { name, .. } => {
            let tag = name.local.as_ref();
            if is_hidden(tag) {
                return;
            }
            let style = style_of(node, inherited, &ctx.rules);
            if style.display == Some(crate::engine::css::Display::None) {
                return;
            }
            if !is_block(tag) {
                // Stray inline element at block level: treat its text as a run.
                let mut run = String::new();
                inline_text(node, &mut run);
                ctx.push_text(&run, &style);
                return;
            }
            let children: Vec<Handle> = node.children.borrow().clone();
            let mut run = String::new();
            for child in children {
                match &child.data {
                    NodeData::Element { name, .. } if is_block(name.local.as_ref()) => {
                        ctx.push_text(&run, &style);
                        run.clear();
                        walk_block(&child, &style, ctx);
                    }
                    _ => inline_text(&child, &mut run),
                }
            }
            ctx.push_text(&run, &style);
        }
        NodeData::Text { contents } => {
            let t = contents.borrow().to_string();
            ctx.push_text(&t, inherited);
        }
        NodeData::Document => {
            for child in node.children.borrow().iter() {
                walk_block(child, inherited, ctx);
            }
        }
        _ => {}
    }
}

/// Concatenate the text of an inline subtree, skipping hidden elements.
fn inline_text(node: &Handle, out: &mut String) {
    match &node.data {
        NodeData::Text { contents } => {
            if !out.is_empty() && !out.ends_with(' ') {
                out.push(' ');
            }
            out.push_str(&contents.borrow());
        }
        NodeData::Element { name, .. } => {
            let tag = name.local.as_ref();
            if is_hidden(tag) {
                return;
            }
            if tag == "br" {
                out.push('\n');
            }
            for child in node.children.borrow().iter() {
                inline_text(child, out);
            }
        }
        _ => {}
    }
}
