//! In-memory HTTP response cache keyed by URL.

use std::collections::HashMap;
use std::time::{Duration, Instant};

use super::http::Response;

pub struct CacheEntry {
    pub response: Response,
    pub stored: Instant,
    pub ttl: Duration,
}

#[derive(Default)]
pub struct Cache {
    entries: HashMap<String, CacheEntry>,
    limit: usize,
}

impl Cache {
    pub fn new(limit: usize) -> Self {
        Self { entries: HashMap::new(), limit }
    }

    pub fn get(&self, url: &str) -> Option<&Response> {
        let e = self.entries.get(url)?;
        if e.stored.elapsed() < e.ttl {
            Some(&e.response)
        } else {
            None
        }
    }

    pub fn put(&mut self, url: String, response: Response, ttl: Duration) {
        if self.entries.len() >= self.limit && !self.entries.contains_key(&url) {
            // Cheap eviction: drop the oldest entry.
            if let Some(oldest) = self
                .entries
                .iter()
                .min_by_key(|(_, e)| e.stored)
                .map(|(k, _)| k.clone())
            {
                self.entries.remove(&oldest);
            }
        }
        self.entries.insert(url, CacheEntry { response, stored: Instant::now(), ttl });
    }

    pub fn clear(&mut self) {
        self.entries.clear();
    }
}
