//! Minimal declarative config reader for the Nova Native userspace.
//!
//! The format is a deliberately small TOML subset so the userspace needs no
//! external parser: `#` comments, `[section]` headers and `key = value`
//! pairs. Values may be bare words, integers, booleans or double-quoted
//! strings. Arrays and nested tables are not supported yet.

use std::collections::BTreeMap;
use std::fmt;
use std::fs;
use std::io;
use std::path::Path;

#[derive(Debug, Clone, Default)]
pub struct Config {
    values: BTreeMap<String, String>,
}

#[derive(Debug)]
pub enum ConfigError {
    Io(io::Error),
    Line { line: usize, message: String },
}

impl fmt::Display for ConfigError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            ConfigError::Io(e) => write!(f, "{e}"),
            ConfigError::Line { line, message } => {
                write!(f, "line {line}: {message}")
            }
        }
    }
}

impl From<io::Error> for ConfigError {
    fn from(e: io::Error) -> Self {
        ConfigError::Io(e)
    }
}

fn unquote(value: &str) -> String {
    let v = value.trim();
    if v.len() >= 2 && v.starts_with('"') && v.ends_with('"') {
        v[1..v.len() - 1].to_string()
    } else {
        v.to_string()
    }
}

impl Config {
    pub fn parse(text: &str) -> Result<Self, ConfigError> {
        let mut values = BTreeMap::new();
        let mut section = String::new();
        for (n, raw) in text.lines().enumerate() {
            let line = raw.trim();
            if line.is_empty() || line.starts_with('#') {
                continue;
            }
            if line.starts_with('[') {
                if !line.ends_with(']') {
                    return Err(ConfigError::Line {
                        line: n + 1,
                        message: "unterminated section header".into(),
                    });
                }
                section = line[1..line.len() - 1].trim().to_string();
                continue;
            }
            let Some((key, value)) = line.split_once('=') else {
                return Err(ConfigError::Line {
                    line: n + 1,
                    message: "expected key = value".into(),
                });
            };
            let key = key.trim();
            if key.is_empty() {
                return Err(ConfigError::Line {
                    line: n + 1,
                    message: "empty key".into(),
                });
            }
            let full = if section.is_empty() {
                key.to_string()
            } else {
                format!("{section}.{key}")
            };
            values.insert(full, unquote(value));
        }
        Ok(Config { values })
    }

    pub fn load(path: impl AsRef<Path>) -> Result<Self, ConfigError> {
        let text = fs::read_to_string(path)?;
        Self::parse(&text)
    }

    pub fn get(&self, section: &str, key: &str) -> Option<&str> {
        let full = if section.is_empty() {
            key.to_string()
        } else {
            format!("{section}.{key}")
        };
        self.values.get(&full).map(String::as_str)
    }

    pub fn get_str(&self, section: &str, key: &str) -> Option<&str> {
        self.get(section, key)
    }

    pub fn get_i64(&self, section: &str, key: &str) -> Option<i64> {
        self.get(section, key)?.parse().ok()
    }

    pub fn get_bool(&self, section: &str, key: &str) -> Option<bool> {
        match self.get(section, key)? {
            "true" | "yes" | "1" | "on" => Some(true),
            "false" | "no" | "0" | "off" => Some(false),
            _ => None,
        }
    }

    pub fn keys(&self) -> impl Iterator<Item = &str> {
        self.values.keys().map(String::as_str)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const SAMPLE: &str = r#"
# comment
[service]
name = "nova-shell"
exec = /usr/bin/nova-shell
restart = always
timeout_ms = 5000
enabled = true

[logging]
level = "info"
"#;

    #[test]
    fn parses_sections_and_types() {
        let c = Config::parse(SAMPLE).unwrap();
        assert_eq!(c.get("service", "name"), Some("nova-shell"));
        assert_eq!(c.get("service", "exec"), Some("/usr/bin/nova-shell"));
        assert_eq!(c.get_i64("service", "timeout_ms"), Some(5000));
        assert_eq!(c.get_bool("service", "enabled"), Some(true));
        assert_eq!(c.get("logging", "level"), Some("info"));
        assert_eq!(c.get("logging", "missing"), None);
    }

    #[test]
    fn rejects_bad_lines() {
        assert!(Config::parse("[service\nname = x").is_err());
        assert!(Config::parse("no equals sign").is_err());
        assert!(Config::parse("= value").is_err());
    }

    #[test]
    fn keys_are_section_qualified() {
        let c = Config::parse(SAMPLE).unwrap();
        let keys: Vec<_> = c.keys().collect();
        assert!(keys.contains(&"service.name"));
        assert!(keys.contains(&"logging.level"));
    }
}
