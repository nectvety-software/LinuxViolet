//! Small levelled logger shared by the Nova Native binaries.
//!
//! Writes `[seconds.millis] LEVEL message` to stderr and, optionally, to a
//! log file (append, created on demand). No external crates: the timestamp
//! is seconds since the process started, which is enough for boot logs.

use std::fs::OpenOptions;
use std::io::Write;
use std::path::Path;
use std::sync::{Mutex, OnceLock};
use std::time::Instant;

#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord)]
pub enum Level {
    Error = 0,
    Warn = 1,
    Info = 2,
    Debug = 3,
}

impl Level {
    pub fn parse(s: &str) -> Option<Level> {
        match s.to_ascii_lowercase().as_str() {
            "error" | "err" => Some(Level::Error),
            "warn" | "warning" => Some(Level::Warn),
            "info" => Some(Level::Info),
            "debug" => Some(Level::Debug),
            _ => None,
        }
    }

    pub fn label(self) -> &'static str {
        match self {
            Level::Error => "ERROR",
            Level::Warn => "WARN",
            Level::Info => "INFO",
            Level::Debug => "DEBUG",
        }
    }
}

fn start() -> &'static Instant {
    static START: OnceLock<Instant> = OnceLock::new();
    START.get_or_init(Instant::now)
}

pub struct Logger {
    level: Level,
    file: Option<Mutex<std::fs::File>>,
}

impl Logger {
    pub fn new(level: Level) -> Self {
        Logger { level, file: None }
    }

    pub fn to_file(level: Level, path: impl AsRef<Path>) -> std::io::Result<Self> {
        let file = OpenOptions::new().create(true).append(true).open(path)?;
        Ok(Logger {
            level,
            file: Some(Mutex::new(file)),
        })
    }

    pub fn level(&self) -> Level {
        self.level
    }

    /// Replaces the log file (e.g. after /opt is mounted, so boot logs
    /// survive a hang/reboot on the persistent userdata partition).
    pub fn set_file(&mut self, path: impl AsRef<Path>) -> std::io::Result<()> {
        let file = OpenOptions::new().create(true).append(true).open(path)?;
        self.file = Some(Mutex::new(file));
        Ok(())
    }

    pub fn enabled(&self, level: Level) -> bool {
        level <= self.level
    }

    pub fn log(&self, level: Level, message: &str) {
        if !self.enabled(level) {
            return;
        }
        let elapsed = start().elapsed();
        let line = format!(
            "[{:>4}.{:03}] {:5} {}\n",
            elapsed.as_secs(),
            elapsed.subsec_millis(),
            level.label(),
            message
        );
        let _ = std::io::stderr().write_all(line.as_bytes());
        if let Some(file) = &self.file {
            if let Ok(mut f) = file.lock() {
                let _ = f.write_all(line.as_bytes());
                let _ = f.flush();
            }
        }
    }

    pub fn error(&self, message: &str) {
        self.log(Level::Error, message);
    }

    pub fn warn(&self, message: &str) {
        self.log(Level::Warn, message);
    }

    pub fn info(&self, message: &str) {
        self.log(Level::Info, message);
    }

    pub fn debug(&self, message: &str) {
        self.log(Level::Debug, message);
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::Read;

    #[test]
    fn level_parsing_and_order() {
        assert_eq!(Level::parse("INFO"), Some(Level::Info));
        assert_eq!(Level::parse("nope"), None);
        assert!(Level::Error < Level::Info);
        let logger = Logger::new(Level::Warn);
        assert!(logger.enabled(Level::Error));
        assert!(logger.enabled(Level::Warn));
        assert!(!logger.enabled(Level::Info));
    }

    #[test]
    fn writes_to_file() {
        let path = std::env::temp_dir().join(format!(
            "nova-logging-{}-{}.log",
            std::process::id(),
            start().elapsed().as_nanos()
        ));
        {
            let logger = Logger::to_file(Level::Debug, &path).unwrap();
            logger.info("hello");
            logger.debug("detail");
        }
        let mut text = String::new();
        std::fs::File::open(&path)
            .unwrap()
            .read_to_string(&mut text)
            .unwrap();
        assert!(text.contains("INFO"), "{text}");
        assert!(text.contains("hello"), "{text}");
        assert!(text.contains("DEBUG"), "{text}");
        assert!(text.contains("detail"), "{text}");
        let _ = std::fs::remove_file(path);
    }
}
