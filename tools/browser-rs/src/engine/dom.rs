//! DOM helpers over `markup5ever_rcdom`: node kinds, element lookups and
//! attribute access used by layout and by the JavaScript bridge.

use markup5ever_rcdom::{Handle, NodeData};

pub type Node = Handle;

pub fn tag_name(node: &Node) -> Option<String> {
    match &node.data {
        NodeData::Element { name, .. } => Some(name.local.to_string()),
        _ => None,
    }
}

pub fn attr(node: &Node, key: &str) -> Option<String> {
    if let NodeData::Element { attrs, .. } = &node.data {
        for a in attrs.borrow().iter() {
            if a.name.local.as_ref().eq_ignore_ascii_case(key) {
                return Some(a.value.to_string());
            }
        }
    }
    None
}

pub fn text_of(node: &Node) -> String {
    let mut out = String::new();
    collect(node, &mut out);
    out
}

fn collect(node: &Node, out: &mut String) {
    if let NodeData::Text { contents } = &node.data {
        out.push_str(&contents.borrow());
    }
    for child in node.children.borrow().iter() {
        collect(child, out);
    }
}

pub fn find_first(node: &Node, tag: &str) -> Option<Node> {
    if tag_name(node).as_deref() == Some(tag) {
        return Some(node.clone());
    }
    for child in node.children.borrow().iter() {
        if let Some(found) = find_first(child, tag) {
            return Some(found);
        }
    }
    None
}

pub fn find_all(node: &Node, tag: &str, out: &mut Vec<Node>) {
    if tag_name(node).as_deref() == Some(tag) {
        out.push(node.clone());
    }
    for child in node.children.borrow().iter() {
        find_all(child, tag, out);
    }
}
