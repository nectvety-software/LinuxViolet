//! Declarative service model for `nova-serviced`.
//!
//! Phase B parses and validates service files; starting, ordering,
//! restarting and health checks are implemented in the service-manager
//! milestone. The format mirrors what the current shell init does with
//! background loops:
//!
//! ```toml
//! [service]
//! name = "nova-shell"
//! exec = "/usr/bin/nova-shell"
//! args = ""
//! after = []
//! restart = "always"      # never | on-failure | always
//! timeout_ms = 0
//! ```

use std::path::Path;

pub use nova_config::{Config, ConfigError};

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum RestartPolicy {
    Never,
    OnFailure,
    Always,
}

impl RestartPolicy {
    pub fn parse(s: &str) -> Option<Self> {
        match s {
            "never" => Some(Self::Never),
            "on-failure" | "on_failure" => Some(Self::OnFailure),
            "always" => Some(Self::Always),
            _ => None,
        }
    }

    pub fn as_str(self) -> &'static str {
        match self {
            Self::Never => "never",
            Self::OnFailure => "on-failure",
            Self::Always => "always",
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ServiceSpec {
    pub name: String,
    pub exec: String,
    pub args: Vec<String>,
    pub after: Vec<String>,
    pub restart: RestartPolicy,
    pub timeout_ms: u64,
}

fn split_list(value: &str) -> Vec<String> {
    value
        .split(|c: char| c == ',' || c == ' ')
        .map(str::trim)
        .filter(|s| !s.is_empty())
        .map(str::to_string)
        .collect()
}

impl ServiceSpec {
    pub fn from_config(c: &Config, section: &str) -> Result<Self, String> {
        let name = c
            .get(section, "name")
            .ok_or_else(|| format!("{section}.name is required"))?
            .to_string();
        let exec = c
            .get(section, "exec")
            .ok_or_else(|| format!("{section}.exec is required"))?
            .to_string();
        let args = c.get(section, "args").map(split_list).unwrap_or_default();
        let after = c.get(section, "after").map(split_list).unwrap_or_default();
        let restart_s = c.get(section, "restart").unwrap_or("on-failure");
        let restart = RestartPolicy::parse(restart_s)
            .ok_or_else(|| format!("{section}.restart: unknown value {restart_s}"))?;
        let timeout_ms = c.get_i64(section, "timeout_ms").unwrap_or(0).max(0) as u64;
        let spec = ServiceSpec { name, exec, args, after, restart, timeout_ms };
        spec.validate()?;
        Ok(spec)
    }

    pub fn load(path: impl AsRef<Path>) -> Result<Self, String> {
        let c = Config::load(path).map_err(|e| e.to_string())?;
        Self::from_config(&c, "service")
    }

    pub fn validate(&self) -> Result<(), String> {
        if self.name.is_empty() {
            return Err("service name is empty".into());
        }
        if !self.exec.starts_with('/') {
            return Err(format!("{}: exec must be an absolute path", self.name));
        }
        if self.name.contains('/') {
            return Err(format!("{}: invalid service name", self.name));
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const SHELL: &str = r#"
[service]
name = "nova-shell"
exec = "/usr/bin/nova-shell"
restart = "always"
timeout_ms = 0
"#;

    #[test]
    fn parses_the_shell_service() {
        let c = Config::parse(SHELL).unwrap();
        let s = ServiceSpec::from_config(&c, "service").unwrap();
        assert_eq!(s.name, "nova-shell");
        assert_eq!(s.exec, "/usr/bin/nova-shell");
        assert_eq!(s.restart, RestartPolicy::Always);
        assert!(s.args.is_empty());
        assert!(s.after.is_empty());
    }

    #[test]
    fn validates_required_fields() {
        let c = Config::parse("[service]\nname = \"x\"\n").unwrap();
        assert!(ServiceSpec::from_config(&c, "service").is_err());
        let c = Config::parse("[service]\nname = \"x\"\nexec = \"rel\"\n").unwrap();
        assert!(ServiceSpec::from_config(&c, "service").is_err());
        let c = Config::parse(
            "[service]\nname = \"x\"\nexec = \"/bin/x\"\nrestart = \"sometimes\"\n",
        )
        .unwrap();
        assert!(ServiceSpec::from_config(&c, "service").is_err());
    }

    #[test]
    fn parses_lists_and_policy() {
        let c = Config::parse(
            "[service]\nname = \"a\"\nexec = \"/bin/a\"\nargs = \"--x 1\"\nafter = \"b, c\"\nrestart = \"on-failure\"\n",
        )
        .unwrap();
        let s = ServiceSpec::from_config(&c, "service").unwrap();
        assert_eq!(s.args, vec!["--x", "1"]);
        assert_eq!(s.after, vec!["b", "c"]);
        assert_eq!(s.restart.as_str(), "on-failure");
    }
}
