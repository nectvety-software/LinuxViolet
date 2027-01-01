//! Nova Browser Core CLI.
//!
//!   nova-browser <url>            fetch, parse and print a summary
//!   nova-browser --text <url>     print the extracted page text
//!   nova-browser --png <url> <out.png>   rasterize the page to PNG
//!
//! This is the headless entry point: the same browser/session/engine code is
//! driven by the LinuxViolet app shell once the platform layer lands.

use std::process::ExitCode;

use nova_browser::browser::loader;
use nova_browser::browser::navigation;
use nova_browser::browser::Session;
use nova_browser::engine::{html::Document, layout, rendering};
use nova_browser::network::http::Client;

#[tokio::main]
async fn main() -> ExitCode {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.is_empty() {
        eprintln!("usage: nova-browser [--text|--png <url> <out.png>] <url>");
        return ExitCode::from(2);
    }
    let (mode, url, out_png) = match args[0].as_str() {
        "--text" if args.len() >= 2 => ("text", args[1].clone(), None),
        // Accept both orders: `--png <url> <out.png>` and `--png <out.png> <url>`.
        "--png" if args.len() >= 3 => {
            let (a, b) = (args[1].clone(), args[2].clone());
            let a_is_png = a.to_ascii_lowercase().ends_with(".png");
            let b_is_png = b.to_ascii_lowercase().ends_with(".png");
            if a_is_png && !b_is_png {
                ("png", b, Some(a))
            } else {
                ("png", a, Some(b))
            }
        }
        other => ("summary", other.to_string(), None),
    };
    // A local path or file:// URL loads straight from disk (no network),
    // which is how unit pages and saved pages are opened.
    let local = url.strip_prefix("file://").map(|p| p.to_string()).filter(|p| {
        std::path::Path::new(p).is_file()
    });
    let url = match (&local, std::path::Path::new(&url).is_file()) {
        (Some(p), _) => format!("file://{p}"),
        (None, true) => format!("file://{url}"),
        _ => navigation::normalize(&url),
    };

    if let Some(path) = local.or_else(|| url.strip_prefix("file://").map(|p| p.to_string())) {
        let body = match std::fs::read(&path) {
            Ok(b) => b,
            Err(e) => {
                eprintln!("nova-browser: read {path}: {e}");
                return ExitCode::FAILURE;
            }
        };
        return finish(mode, &url, &body, 200, None, out_png);
    }

    let client = match Client::new() {
        Ok(c) => c,
        Err(e) => {
            eprintln!("nova-browser: {e}");
            return ExitCode::FAILURE;
        }
    };
    let resp = match client.get(&url).await {
        Ok(r) => r,
        Err(e) => {
            eprintln!("nova-browser: {e}");
            return ExitCode::FAILURE;
        }
    };
    if !resp.is_ok() {
        eprintln!("nova-browser: HTTP {}", resp.status);
        return ExitCode::FAILURE;
    }

    let text = resp.text();
    let html = loader::inline_subresources(&client, &text, &resp.url).await;
    finish(
        mode,
        resp.url.as_str(),
        html.as_bytes(),
        resp.status,
        resp.content_type.as_deref(),
        out_png,
    )
}

fn finish(
    mode: &str,
    page_url: &str,
    body: &[u8],
    status: u16,
    content_type: Option<&str>,
    out_png: Option<String>,
) -> ExitCode {
    let webpage_url = page_url;
    let doc = Document::parse_page(body, webpage_url);
    let mut session = Session::new();
    session.active_tab_mut().navigate(webpage_url.to_string());
    let title = doc.title().unwrap_or_default();
    session.active_tab_mut().set_document(doc);

    match mode {
        "text" => println!("{}", session.active_tab().document.as_ref().unwrap().text()),
        "png" => {
            let doc = session.active_tab().document.as_ref().unwrap();
            let layout = layout::block_layout(doc, 1080.0, 24.0);
            let height = (layout.height.ceil() as u32).clamp(256, 8000);
            let frame = rendering::rasterize(&layout, 1080, height, [255, 255, 255, 255]);
            match frame.png() {
                Ok(bytes) => {
                    let path = out_png.unwrap();
                    if let Err(e) = std::fs::write(&path, bytes) {
                        eprintln!("nova-browser: write {path}: {e}");
                        return ExitCode::FAILURE;
                    }
                    println!("wrote {path} ({width}x{height})", width = 1080, height = height);
                }
                Err(e) => {
                    eprintln!("nova-browser: {e}");
                    return ExitCode::FAILURE;
                }
            }
        }
        _ => {
            let doc = session.active_tab().document.as_ref().unwrap();
            let text = doc.text();
            let preview: String = text.chars().take(300).collect();
            println!("status: {status}");
            println!("url: {page_url}");
            println!("content-type: {}", content_type.unwrap_or_default());
            println!("bytes: {}", body.len());
            println!("title: {title}");
            println!("text: {} chars", text.chars().count());
            println!("---");
            println!("{preview}");
        }
    }
    ExitCode::SUCCESS
}
