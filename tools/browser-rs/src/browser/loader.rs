//! Subresource loading: pulls the page's external stylesheets and scripts and
//! inlines them so the JS bridge and the CSS cascade see them. Keeps the
//! fetch budget small (see MAX_SUBRESOURCES) and resolves every URL against
//! the page address.

use url::Url;

use crate::network::http::Client;

const MAX_SUBRESOURCES: usize = 24;
const MAX_BODY: usize = 2 * 1024 * 1024;

/// Fetch `<link rel="stylesheet">` and `<script src>` targets and splice
/// their contents into the document. Failures leave the tag untouched.
pub async fn inline_subresources(client: &Client, html: &str, base: &Url) -> String {
    let mut out = String::with_capacity(html.len());
    let mut rest = html;
    let mut fetched = 0usize;

    while let Some((start, is_link)) = find_tag(rest) {
        out.push_str(&rest[..start]);
        let after = &rest[start..];
        let Some(end) = after.find('>') else {
            out.push_str(after);
            return out;
        };
        let tag = &after[..=end];
        let attrs = parse_attrs(tag);
        let attr = |name: &str| {
            attrs
                .iter()
                .find(|(k, _)| k.eq_ignore_ascii_case(name))
                .map(|(_, v)| v.clone())
        };

        if is_link {
            let is_css = attr("rel")
                .map(|r| r.split_whitespace().any(|w| w.eq_ignore_ascii_case("stylesheet")))
                .unwrap_or(false);
            if is_css && fetched < MAX_SUBRESOURCES {
                if let Some(url) = attr("href").and_then(|h| base.join(&h).ok()) {
                    fetched += 1;
                    match fetch_text(client, &url).await {
                        Some(css) => {
                            out.push_str("<style>");
                            out.push_str(&css);
                            out.push_str("</style>");
                        }
                        None => out.push_str(tag),
                    }
                    rest = &after[end + 1..];
                    continue;
                }
            }
            out.push_str(tag);
            rest = &after[end + 1..];
            continue;
        }

        // <script src=…>: the element spans until its closing tag.
        let close = find_close_script(after)
            .map(|i| i + "</script>".len())
            .unwrap_or(end + 1);
        let whole = &after[..close];
        if let Some(src) = attr("src") {
            if fetched < MAX_SUBRESOURCES {
                if let Some(url) = base.join(&src).ok() {
                    fetched += 1;
                    if let Some(js) = fetch_text(client, &url).await {
                        out.push_str("<script>");
                        out.push_str(&js.replace("</script", "<\\/script"));
                        out.push_str("</script>");
                        rest = &after[close..];
                        continue;
                    }
                }
            }
        }
        out.push_str(whole);
        rest = &after[close..];
    }
    out.push_str(rest);
    out
}

async fn fetch_text(client: &Client, url: &Url) -> Option<String> {
    if !matches!(url.scheme(), "http" | "https") {
        return None;
    }
    let resp = client.get(url.as_str()).await.ok()?;
    if !resp.is_ok() || resp.body.len() > MAX_BODY {
        return None;
    }
    Some(resp.text())
}

/// Byte offset of the next `<link` or `<script` tag start.
fn find_tag(html: &str) -> Option<(usize, bool)> {
    let lower = html.to_ascii_lowercase();
    let link = lower.find("<link");
    let script = lower.find("<script");
    match (link, script) {
        (Some(l), Some(s)) if l <= s => Some((l, true)),
        (Some(_), Some(s)) => Some((s, false)),
        (Some(l), None) => Some((l, true)),
        (None, Some(s)) => Some((s, false)),
        (None, None) => None,
    }
}

fn find_close_script(html: &str) -> Option<usize> {
    html.to_ascii_lowercase().find("</script>")
}

/// Very small attribute parser for a single tag string.
fn parse_attrs(tag: &str) -> Vec<(String, String)> {
    let mut out = Vec::new();
    let body = tag
        .trim_start_matches('<')
        .trim_start_matches(|c: char| c.is_ascii_alphanumeric())
        .trim_end_matches('>');
    let bytes = body.as_bytes();
    let mut i = 0;
    while i < bytes.len() {
        while i < bytes.len() && (bytes[i] as char).is_ascii_whitespace() {
            i += 1;
        }
        let key_start = i;
        while i < bytes.len() && !(bytes[i] as char).is_ascii_whitespace() && bytes[i] != b'=' {
            i += 1;
        }
        if key_start == i {
            i += 1;
            continue;
        }
        let key = body[key_start..i].to_string();
        while i < bytes.len() && (bytes[i] as char).is_ascii_whitespace() {
            i += 1;
        }
        let mut value = String::new();
        if i < bytes.len() && bytes[i] == b'=' {
            i += 1;
            while i < bytes.len() && (bytes[i] as char).is_ascii_whitespace() {
                i += 1;
            }
            if i < bytes.len() && (bytes[i] == b'"' || bytes[i] == b'\'') {
                let quote = bytes[i];
                i += 1;
                let v_start = i;
                while i < bytes.len() && bytes[i] != quote {
                    i += 1;
                }
                value = body[v_start..i].to_string();
                i = (i + 1).min(bytes.len());
            } else {
                let v_start = i;
                while i < bytes.len() && !(bytes[i] as char).is_ascii_whitespace() {
                    i += 1;
                }
                value = body[v_start..i].to_string();
            }
        }
        if !key.is_empty() {
            out.push((key, value));
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::parse_attrs;

    #[test]
    fn attributes_parse_quoted_and_bare() {
        let a = parse_attrs(r#"<link rel="stylesheet" href=/s.css media=screen>"#);
        assert_eq!(a[0], ("rel".into(), "stylesheet".into()));
        assert_eq!(a[1], ("href".into(), "/s.css".into()));
        assert_eq!(a[2], ("media".into(), "screen".into()));
    }

    #[test]
    fn attributes_parse_single_quotes() {
        let a = parse_attrs("<script src='a.js' defer>");
        assert_eq!(a[0], ("src".into(), "a.js".into()));
        assert_eq!(a[1], ("defer".into(), "".into()));
    }
}
