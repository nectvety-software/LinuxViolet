//! CSS: declarations parsed from inline `style="..."` attributes and
//! `<style>` blocks. The selector/cascade engine is incremental: rules with
//! simple tag/class/id selectors apply today; at-rule and combinators come
//! with the layout pass.

#[derive(Debug, Default, Clone)]
pub struct Style {
    pub color: Option<[u8; 4]>,
    pub background: Option<[u8; 4]>,
    pub font_size_px: Option<f32>,
    pub bold: bool,
    pub italic: bool,
    pub text_align: Option<Align>,
    pub display: Option<Display>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Align {
    Left,
    Center,
    Right,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Display {
    Block,
    Inline,
    None,
}

impl Style {
    pub fn merge(&mut self, other: &Style) {
        if other.color.is_some() {
            self.color = other.color;
        }
        if other.background.is_some() {
            self.background = other.background;
        }
        if other.font_size_px.is_some() {
            self.font_size_px = other.font_size_px;
        }
        if other.text_align.is_some() {
            self.text_align = other.text_align;
        }
        if other.display.is_some() {
            self.display = other.display;
        }
        self.bold |= other.bold;
        self.italic |= other.italic;
    }
}

/// Parse `key: value; ...` declarations into a `Style`.
pub fn parse_declarations(input: &str) -> Style {
    let mut s = Style::default();
    for decl in input.split(';') {
        let Some((key, value)) = decl.split_once(':') else { continue };
        let key = key.trim().to_ascii_lowercase();
        let value = value.trim();
        match key.as_str() {
            "color" => s.color = parse_color(value),
            "background" | "background-color" => s.background = parse_color(value),
            "font-size" => s.font_size_px = value.trim_end_matches("px").parse::<f32>().ok(),
            "font-weight" => s.bold = value == "bold" || value.parse::<u32>().map(|v| v >= 600).unwrap_or(false),
            "font-style" => s.italic = value == "italic",
            "text-align" => {
                s.text_align = match value {
                    "center" => Some(Align::Center),
                    "right" => Some(Align::Right),
                    "left" => Some(Align::Left),
                    _ => None,
                }
            }
            "display" => {
                s.display = match value {
                    "block" => Some(Display::Block),
                    "inline" => Some(Display::Inline),
                    "none" => Some(Display::None),
                    _ => None,
                }
            }
            _ => {}
        }
    }
    s
}

pub fn parse_color(v: &str) -> Option<[u8; 4]> {
    let v = v.trim();
    if let Some(hex) = v.strip_prefix('#') {
        let h = hex.trim();
        let parse = |s: &str| u8::from_str_radix(s, 16).ok();
        return match h.len() {
            3 => Some([
                parse(&h[0..1])? * 17,
                parse(&h[1..2])? * 17,
                parse(&h[2..3])? * 17,
                255,
            ]),
            6 => Some([parse(&h[0..2])?, parse(&h[2..4])?, parse(&h[4..6])?, 255]),
            8 => Some([
                parse(&h[0..2])?,
                parse(&h[2..4])?,
                parse(&h[4..6])?,
                parse(&h[6..8])?,
            ]),
            _ => None,
        };
    }
    match v.to_ascii_lowercase().as_str() {
        "black" => Some([0, 0, 0, 255]),
        "white" => Some([255, 255, 255, 255]),
        "red" => Some([255, 0, 0, 255]),
        "green" => Some([0, 128, 0, 255]),
        "blue" => Some([0, 0, 255, 255]),
        "gray" | "grey" => Some([128, 128, 128, 255]),
        _ => None,
    }
}

/// Simple selector: a tag, a `.class`, a `#id`, a `tag.class`, or `*`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Selector {
    Any,
    Tag(String),
    Class(String),
    Id(String),
    TagClass(String, String),
}

#[derive(Debug, Clone)]
pub struct Rule {
    pub selector: Selector,
    pub style: Style,
    /// Source order, later rules win on equal specificity.
    pub order: usize,
}

impl Selector {
    pub fn specificity(&self) -> u32 {
        match self {
            Selector::Any => 0,
            Selector::Tag(_) => 1,
            Selector::Class(_) | Selector::TagClass(_, _) => 10,
            Selector::Id(_) => 100,
        }
    }

    pub fn matches(&self, tag: &str, id: Option<&str>, class: Option<&str>) -> bool {
        match self {
            Selector::Any => true,
            Selector::Tag(t) => t.eq_ignore_ascii_case(tag),
            Selector::Class(c) => class.map(|v| v.split_whitespace().any(|x| x == c)).unwrap_or(false),
            Selector::Id(i) => id.map(|v| v == i).unwrap_or(false),
            Selector::TagClass(t, c) => {
                t.eq_ignore_ascii_case(tag)
                    && class.map(|v| v.split_whitespace().any(|x| x == c)).unwrap_or(false)
            }
        }
    }
}

fn parse_selector(raw: &str) -> Option<Selector> {
    let s = raw.trim();
    if s.is_empty() {
        return None;
    }
    if s == "*" {
        return Some(Selector::Any);
    }
    // Descendant/child combinators are not modelled yet: take the last part.
    let last = s.split(|c| c == '>' || c == '+' || c == '~').last().unwrap_or(s).trim();
    let part = last.split_whitespace().last().unwrap_or(last);
    if part.starts_with('#') && part.len() > 1 {
        return Some(Selector::Id(part[1..].to_string()));
    }
    if part.starts_with('.') && part.len() > 1 {
        return Some(Selector::Class(part[1..].to_string()));
    }
    if let Some((tag, class)) = part.split_once('.') {
        if !tag.is_empty() && !class.is_empty() {
            return Some(Selector::TagClass(tag.to_string(), class.to_string()));
        }
    }
    if part.chars().all(|c| c.is_ascii_alphanumeric() || c == '-') {
        return Some(Selector::Tag(part.to_string()));
    }
    None
}

/// Parse a `<style>` body into rules. At-rules (`@media`, `@import`, …) are
/// skipped; comma-separated selector lists expand into one rule each.
pub fn parse_stylesheet(css: &str) -> Vec<Rule> {
    let mut cleaned = String::with_capacity(css.len());
    let mut chars = css.chars().peekable();
    while let Some(c) = chars.next() {
        if c == '/' && chars.peek() == Some(&'*') {
            chars.next();
            while let Some(c2) = chars.next() {
                if c2 == '*' && chars.peek() == Some(&'/') {
                    chars.next();
                    break;
                }
            }
            continue;
        }
        cleaned.push(c);
    }
    let mut rules = Vec::new();
    let mut depth = 0usize;
    let mut item = String::new();
    for c in cleaned.chars() {
        match c {
            '{' => {
                depth += 1;
                if depth == 1 {
                    item.push('\u{0}');
                } else {
                    item.push(c);
                }
            }
            '}' => {
                if depth == 1 {
                    let mut parts = item.splitn(2, '\u{0}');
                    let sel = parts.next().unwrap_or("").to_string();
                    let body = parts.next().unwrap_or("").to_string();
                    item.clear();
                    if !sel.trim_start().starts_with('@') {
                        let style = parse_declarations(&body);
                        for one in sel.split(',') {
                            if let Some(selector) = parse_selector(one) {
                                let order = rules.len();
                                rules.push(Rule { selector, style: style.clone(), order });
                            }
                        }
                    }
                }
                depth = depth.saturating_sub(1);
                if depth > 0 {
                    item.push(c);
                }
            }
            _ => {
                if depth > 0 || !c.is_whitespace() {
                    item.push(c);
                }
            }
        }
    }
    rules
}

/// Apply the rules that match an element, lowest precedence first. Later
/// rules of equal specificity win because they merge after earlier ones.
pub fn matched_style(rules: &[Rule], tag: &str, id: Option<&str>, class: Option<&str>) -> Style {
    let mut hits: Vec<&Rule> = rules
        .iter()
        .filter(|r| r.selector.matches(tag, id, class))
        .collect();
    hits.sort_by_key(|r| (r.selector.specificity(), r.order));
    let mut out = Style::default();
    for r in hits {
        out.merge(&r.style);
    }
    out
}
