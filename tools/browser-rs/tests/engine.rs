use nova_browser::browser::navigation::normalize;
use nova_browser::browser::Session;
use nova_browser::engine::css::{parse_color, parse_declarations};
use nova_browser::engine::dom::{attr, find_first};
use nova_browser::engine::html::Document;
use nova_browser::engine::layout::block_layout;
use nova_browser::security::{is_local_host, same_origin};
use url::Url;

fn example() -> &'static [u8] {
    b"<!doctype html><html><head><title>Hello Nova</title></head>\
      <body><h1 style=\"color:#ff0000;font-size:32px\">Title</h1>\
      <p class=\"lead\">First paragraph with <a href=\"/x\">a link</a>.</p>\
      <script>var x = 1;</script></body></html>"
}

#[test]
fn parses_title_and_text() {
    let doc = Document::parse(example());
    assert_eq!(doc.title().as_deref(), Some("Hello Nova"));
    let text = doc.text();
    assert!(text.contains("First paragraph"));
    assert!(!text.contains("var x = 1"), "script bodies stay out of text");
}

#[test]
fn dom_attr_and_lookup() {
    let doc = Document::parse(example());
    let p = find_first(&doc.dom.document, "p").expect("p element");
    assert_eq!(attr(&p, "class").as_deref(), Some("lead"));
}

#[test]
fn css_declarations() {
    let s = parse_declarations("color:#ff0000; font-size: 20px; text-align:center");
    assert_eq!(s.color, Some([255, 0, 0, 255]));
    assert_eq!(s.font_size_px, Some(20.0));
    assert_eq!(parse_color("#abc"), Some([0xaa, 0xbb, 0xcc, 255]));
}

#[test]
fn block_layout_stacks_boxes() {
    let doc = Document::parse(example());
    let l = block_layout(&doc, 400.0, 10.0);
    assert!(l.items.len() >= 2);
    assert!(l.items[1].y > l.items[0].y);
    assert!(l.height > 0.0);
}

#[test]
fn url_normalisation() {
    assert_eq!(normalize("example.com"), "https://example.com");
    assert_eq!(normalize("https://example.com"), "https://example.com");
    assert!(normalize("hello world").starts_with("https://duckduckgo.com/"));
}

#[test]
fn tabs_navigation() {
    let mut s = Session::new();
    s.active_tab_mut().navigate("https://a.example/");
    s.active_tab_mut().navigate("https://b.example/");
    assert!(s.active_tab().can_go_back());
    assert_eq!(s.active_tab_mut().back(), Some("https://a.example/"));
    assert_eq!(s.active_tab_mut().forward(), Some("https://b.example/"));
    let n = s.open_tab(Some("https://c.example/"));
    assert_eq!(n, 1);
    s.close_tab(1);
    assert_eq!(s.tabs.len(), 1);
}

#[test]
fn origin_policy() {
    let a = Url::parse("https://example.com/a").unwrap();
    let b = Url::parse("https://example.com/b").unwrap();
    let c = Url::parse("http://example.com/").unwrap();
    assert!(same_origin(&a, &b));
    assert!(!same_origin(&a, &c));
    assert!(is_local_host(&Url::parse("http://192.168.1.5/").unwrap()));
    assert!(!is_local_host(&Url::parse("https://example.com/").unwrap()));
}

#[test]
fn layout_skips_hidden_and_renders_text() {
    use nova_browser::engine::rendering;
    let doc = Document::parse(
        b"<html><head><title>T</title><style>p{color:red}</style></head>\
          <body><h1>Cao</h1><p>Ti\xe1\xba\xbfng Vi\xe1\xbb\x87t</p></body></html>",
    );
    let l = block_layout(&doc, 400.0, 10.0);
    let texts: Vec<String> = l.items.iter().filter_map(|i| i.text.clone()).collect();
    assert_eq!(texts, vec!["Cao".to_string(), "Ti\u{1ebf}ng Vi\u{1ec7}t".to_string()]);
    let h = l.height.ceil() as u32;
    let frame = rendering::rasterize(&l, 400, h.max(64), [255, 255, 255, 255]);
    let dark = frame.rgba().chunks(4).filter(|p| p[0] < 128).count();
    assert!(dark > 50, "text pixels drawn: {dark}");
}

#[test]
fn wrap_fits_width() {
    use nova_browser::graphics::text::fonts;
    let lines = fonts().wrap("mot hai ba bon nam sau bay tam", 16.0, false, 60.0);
    assert!(lines.len() > 1);
    for line in &lines {
        assert!(fonts().width(line, 16.0, false) <= 60.0 || line.split(' ').count() == 1);
    }
}

#[test]
fn stylesheet_rules_apply_by_specificity() {
    use nova_browser::engine::css::{matched_style, parse_stylesheet};
    let rules = parse_stylesheet(
        "body{background:#f4f4f4} h1{color:#1a4d8f;font-size:36px}\
         .note{background:#fde68a} #lead{color:#065f46}",
    );
    assert_eq!(rules.len(), 4);
    let h1 = matched_style(&rules, "h1", None, None);
    assert_eq!(h1.color, Some([0x1a, 0x4d, 0x8f, 255]));
    assert_eq!(h1.font_size_px, Some(36.0));
    let lead = matched_style(&rules, "p", Some("lead"), Some("note"));
    assert_eq!(lead.color, Some([0x06, 0x5f, 0x46, 255]));
    assert_eq!(lead.background, Some([0xfd, 0xe6, 0x8a, 255]));
    assert!(parse_stylesheet("@media screen { p { color: red } }").is_empty());
}

#[test]
fn scripts_run_and_mutate_dom() {
    use nova_browser::engine::javascript::run_page_scripts;
    let html = "<html><head><title>T</title></head><body>\
        <div id=\"out\">before</div>\
        <script>document.getElementById('out').textContent = 'after';\
        document.title = 'New Title';</script></body></html>";
    let page = run_page_scripts(html, "https://example.test/").expect("scripts ran");
    let doc = Document::parse(page.html.as_bytes());
    assert_eq!(doc.title().as_deref(), Some("New Title"));
    assert!(doc.text().contains("after"), "dom mutated: {}", doc.text());
}

#[test]
fn styles_survive_script_serialisation() {
    let html = b"<html><head><style>h1{color:#1a4d8f}</style></head>\
        <body><h1 id=\"h\">old</h1><script>document.getElementById('h').textContent='new';</script></body></html>";
    let doc = Document::parse_page(html, "https://example.test/");
    assert_eq!(doc.text(), "new");
    let l = block_layout(&doc, 400.0, 10.0);
    assert_eq!(l.items[0].style.color, Some([0x1a, 0x4d, 0x8f, 255]));
}
