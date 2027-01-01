//! Async HTTP(S) client. TLS is handled by rustls through reqwest; the
//! system certificate store is validated and never bypassed.

use std::fmt;
use std::time::Duration;

use url::Url;

#[derive(Debug)]
pub enum HttpError {
    InvalidUrl(String),
    Request(String),
}

impl fmt::Display for HttpError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            HttpError::InvalidUrl(s) => write!(f, "invalid url: {s}"),
            HttpError::Request(s) => write!(f, "request failed: {s}"),
        }
    }
}

impl std::error::Error for HttpError {}

pub struct Response {
    pub url: Url,
    pub status: u16,
    pub content_type: Option<String>,
    pub body: Vec<u8>,
}

impl Response {
    pub fn text(&self) -> String {
        // Lossy is enough for the first cut: meta charset / UTF-8 are the
        // common cases and invalid bytes must never abort a page.
        String::from_utf8_lossy(&self.body).into_owned()
    }

    pub fn is_ok(&self) -> bool {
        (200..400).contains(&self.status)
    }
}

pub struct Client {
    inner: reqwest::Client,
}

impl Client {
    pub fn new() -> Result<Self, HttpError> {
        let inner = reqwest::Client::builder()
            .user_agent(concat!("Mozilla/5.0 (Linux; NovaLinux arm64) NovaBrowser/", env!("CARGO_PKG_VERSION")))
            .timeout(Duration::from_secs(20))
            .connect_timeout(Duration::from_secs(8))
            .redirect(reqwest::redirect::Policy::limited(8))
            .cookie_store(true)
            .build()
            .map_err(|e| HttpError::Request(e.to_string()))?;
        Ok(Self { inner })
    }

    pub async fn get(&self, raw: &str) -> Result<Response, HttpError> {
        let url = Url::parse(raw).map_err(|e| HttpError::InvalidUrl(e.to_string()))?;
        match url.scheme() {
            "http" | "https" => {}
            _ => return Err(HttpError::InvalidUrl(format!("unsupported scheme {}", url.scheme()))),
        }
        let resp = self
            .inner
            .get(url.clone())
            .send()
            .await
            .map_err(|e| HttpError::Request(e.to_string()))?;
        let final_url = resp.url().clone();
        let status = resp.status().as_u16();
        let content_type = resp
            .headers()
            .get(reqwest::header::CONTENT_TYPE)
            .and_then(|v| v.to_str().ok())
            .map(|s| s.to_string());
        let body = resp
            .bytes()
            .await
            .map_err(|e| HttpError::Request(e.to_string()))?
            .to_vec();
        Ok(Response { url: final_url, status, content_type, body })
    }
}
