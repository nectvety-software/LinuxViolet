//! Security policy: same-origin comparison, blocked-scheme checks and a
//! permission model for the web content.

use url::Url;

/// Origin = scheme + host + port; used for cookie and storage isolation.
pub fn origin(url: &Url) -> String {
    let host = url.host_str().unwrap_or("");
    let port = url.port_or_known_default().unwrap_or(0);
    format!("{}://{}:{}", url.scheme(), host, port)
}

pub fn same_origin(a: &Url, b: &Url) -> bool {
    origin(a) == origin(b)
}

/// Schemes the engine may load in a top-level navigation.
pub fn is_navigable_scheme(url: &Url) -> bool {
    matches!(url.scheme(), "http" | "https" | "about" | "file")
}

/// Private/loopback targets: allowed only when the page itself is local, so
/// a remote page cannot probe the device network.
pub fn is_local_host(url: &Url) -> bool {
    match url.host_str() {
        Some(h) => {
            matches!(h, "localhost" | "127.0.0.1" | "::1") || h.starts_with("192.168.")
        }
        None => false,
    }
}
