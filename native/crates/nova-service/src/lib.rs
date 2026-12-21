//! Service model and manager for `nova-serviced`.
//!
//! Loads declarative TOML service files, orders them by `after`, starts and
//! stops processes, applies restart policy with backoff, enforces an optional
//! per-service timeout and exposes status for the CLI. Health is "process is
//! alive" in this milestone; richer probes come later.
//!
//! The daemon owns the manager; the CLI talks to it over a Unix socket with
//! the `nova-ipc` framing.

use std::path::Path;
use std::process::{Child, Command};
use std::time::{Duration, Instant};

use nova_config::Config;
use nova_logging::Logger;

pub use nova_config::ConfigError as ServiceConfigError;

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

fn split_list(value: &str) -> Vec<String> {
    value
        .split(|c: char| c == ',' || c == ' ')
        .map(str::trim)
        .filter(|s| !s.is_empty())
        .map(str::to_string)
        .collect()
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ServiceSpec {
    pub name: String,
    pub exec: String,
    pub args: Vec<String>,
    pub after: Vec<String>,
    pub restart: RestartPolicy,
    pub critical: bool,
    pub max_restarts: u32,
    pub restart_delay_ms: u64,
    pub timeout_ms: u64,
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
        let restart_s = c.get(section, "restart").unwrap_or("on-failure");
        let restart = RestartPolicy::parse(restart_s)
            .ok_or_else(|| format!("{section}.restart: unknown value {restart_s}"))?;
        let spec = ServiceSpec {
            name,
            exec,
            args: c.get(section, "args").map(split_list).unwrap_or_default(),
            after: c.get(section, "after").map(split_list).unwrap_or_default(),
            restart,
            critical: c.get_bool(section, "critical").unwrap_or(false),
            max_restarts: c
                .get_i64(section, "max_restarts")
                .unwrap_or(5)
                .clamp(0, 1000) as u32,
            restart_delay_ms: c
                .get_i64(section, "restart_delay_ms")
                .unwrap_or(500)
                .clamp(0, 60000) as u64,
            timeout_ms: c
                .get_i64(section, "timeout_ms")
                .unwrap_or(0)
                .clamp(0, 3_600_000) as u64,
        };
        spec.validate()?;
        Ok(spec)
    }

    pub fn load(path: impl AsRef<Path>) -> Result<Self, String> {
        let c = Config::load(path).map_err(|e| e.to_string())?;
        Self::from_config(&c, "service")
    }

    /// Loads every `*.toml` in `dir` (sorted). A missing directory is an
    /// error: an empty service set is almost never what the caller wants.
    pub fn load_dir(dir: impl AsRef<Path>) -> Result<Vec<Self>, String> {
        let dir = dir.as_ref();
        let mut files: Vec<_> = std::fs::read_dir(dir)
            .map_err(|e| format!("{}: {e}", dir.display()))?
            .filter_map(Result::ok)
            .map(|e| e.path())
            .filter(|p| p.extension().map(|e| e == "toml").unwrap_or(false))
            .collect();
        files.sort();
        files.iter().map(Self::load).collect()
    }

    pub fn validate(&self) -> Result<(), String> {
        if self.name.is_empty() {
            return Err("service name is empty".into());
        }
        if self.name.contains('/') || self.name.contains('.') {
            return Err(format!("{}: invalid service name", self.name));
        }
        if !self.exec.starts_with('/') {
            return Err(format!("{}: exec must be an absolute path", self.name));
        }
        Ok(())
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ServiceState {
    Stopped,
    Running,
    Backoff,
    Failed,
}

impl ServiceState {
    pub fn as_str(self) -> &'static str {
        match self {
            Self::Stopped => "stopped",
            Self::Running => "running",
            Self::Backoff => "backoff",
            Self::Failed => "failed",
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ServiceStatus {
    pub name: String,
    pub state: &'static str,
    pub pid: i32,
    pub restarts: u32,
    pub detail: String,
}

impl ServiceStatus {
    pub fn line(&self) -> String {
        format!(
            "{:<20} {:<8} pid={:<7} restarts={} {}",
            self.name, self.state, self.pid, self.restarts, self.detail
        )
    }
}

struct Service {
    spec: ServiceSpec,
    child: Option<Child>,
    pid: libc::pid_t,
    state: ServiceState,
    restarts: u32,
    started_at: Option<Instant>,
    backoff_at: Option<Instant>,
    last_error: Option<String>,
}

/// Orders services so every `after` dependency comes first (Kahn).
pub fn order(specs: &[ServiceSpec]) -> Result<Vec<usize>, String> {
    use std::collections::{BTreeMap, VecDeque};
    let mut index = BTreeMap::new();
    for (i, s) in specs.iter().enumerate() {
        if index.insert(s.name.as_str(), i).is_some() {
            return Err(format!("duplicate service name: {}", s.name));
        }
    }
    let mut indegree = vec![0usize; specs.len()];
    let mut edges = vec![Vec::new(); specs.len()];
    for (i, s) in specs.iter().enumerate() {
        for dep in &s.after {
            let Some(&d) = index.get(dep.as_str()) else {
                return Err(format!("{}: unknown dependency {dep}", s.name));
            };
            edges[d].push(i);
            indegree[i] += 1;
        }
    }
    let mut queue: VecDeque<usize> = (0..specs.len()).filter(|i| indegree[*i] == 0).collect();
    let mut out = Vec::with_capacity(specs.len());
    while let Some(i) = queue.pop_front() {
        out.push(i);
        for &j in &edges[i] {
            indegree[j] -= 1;
            if indegree[j] == 0 {
                queue.push_back(j);
            }
        }
    }
    if out.len() != specs.len() {
        return Err("service dependency cycle".into());
    }
    Ok(out)
}

pub struct Manager {
    logger: Logger,
    services: Vec<Service>,
    order: Vec<usize>,
    shutdown_timeout: Duration,
}

impl Manager {
    pub fn new(
        logger: Logger,
        specs: Vec<ServiceSpec>,
        shutdown_timeout: Duration,
    ) -> Result<Self, String> {
        let order = order(&specs)?;
        let services = specs
            .into_iter()
            .map(|spec| Service {
                spec,
                child: None,
                pid: 0,
                state: ServiceState::Stopped,
                restarts: 0,
                started_at: None,
                backoff_at: None,
                last_error: None,
            })
            .collect();
        Ok(Manager {
            logger,
            services,
            order,
            shutdown_timeout,
        })
    }

    pub fn logger(&self) -> &Logger {
        &self.logger
    }

    fn index(&self, name: &str) -> Option<usize> {
        self.services.iter().position(|s| s.spec.name == name)
    }

    pub fn names(&self) -> Vec<String> {
        self.services.iter().map(|s| s.spec.name.clone()).collect()
    }

    pub fn statuses(&self) -> Vec<ServiceStatus> {
        self.services
            .iter()
            .map(|s| ServiceStatus {
                name: s.spec.name.clone(),
                state: s.state.as_str(),
                pid: s.pid,
                restarts: s.restarts,
                detail: s.last_error.clone().unwrap_or_default(),
            })
            .collect()
    }

    pub fn status(&self, name: &str) -> Option<ServiceStatus> {
        self.statuses().into_iter().find(|s| s.name == name)
    }

    fn spawn(&mut self, i: usize) {
        if self.services[i].child.is_some() {
            return;
        }
        let name = self.services[i].spec.name.clone();
        let exec = self.services[i].spec.exec.clone();
        let args = self.services[i].spec.args.clone();
        match Command::new(&exec).args(&args).spawn() {
            Ok(child) => {
                let pid = child.id() as libc::pid_t;
                self.services[i].pid = pid;
                self.services[i].child = Some(child);
                self.services[i].state = ServiceState::Running;
                self.services[i].started_at = Some(Instant::now());
                self.services[i].backoff_at = None;
                self.services[i].last_error = None;
                self.logger
                    .info(&format!("service {name}: start pid={pid} exec={exec}"));
            }
            Err(e) => {
                let msg = format!("spawn failed: {e}");
                self.logger.error(&format!("service {name}: {msg}"));
                self.services[i].last_error = Some(msg);
                self.schedule_restart(i, false);
            }
        }
    }

    pub fn start(&mut self, name: &str) -> Result<(), String> {
        let i = self
            .index(name)
            .ok_or_else(|| format!("unknown service: {name}"))?;
        if self.services[i].state == ServiceState::Running {
            return Err(format!("{name}: already running"));
        }
        let deps = self.services[i].spec.after.clone();
        for dep in &deps {
            let di = self
                .index(dep)
                .ok_or_else(|| format!("{name}: unknown dependency {dep}"))?;
            if self.services[di].state != ServiceState::Running {
                return Err(format!("{name}: dependency {dep} is not running"));
            }
        }
        self.spawn(i);
        if self.services[i].state == ServiceState::Running {
            Ok(())
        } else {
            Err(format!("{name}: failed to start"))
        }
    }

    pub fn start_all(&mut self) {
        for i in self.order.clone() {
            self.spawn(i);
        }
    }

    /// Sends SIGTERM, waits up to the shutdown timeout, then SIGKILLs.
    pub fn stop(&mut self, name: &str) -> Result<(), String> {
        let i = self
            .index(name)
            .ok_or_else(|| format!("unknown service: {name}"))?;
        self.stop_index(i);
        Ok(())
    }

    fn stop_index(&mut self, i: usize) {
        let Some(mut child) = self.services[i].child.take() else {
            self.services[i].state = ServiceState::Stopped;
            self.services[i].pid = 0;
            return;
        };
        let name = self.services[i].spec.name.clone();
        let pid = child.id() as libc::pid_t;
        self.logger
            .info(&format!("service {name}: stopping pid={pid}"));
        // SAFETY: pid was returned by spawn and we still own the child.
        unsafe {
            libc::kill(pid, libc::SIGTERM);
        }
        let deadline = Instant::now() + self.shutdown_timeout;
        loop {
            match child.try_wait() {
                Ok(Some(_)) => break,
                Ok(None) if Instant::now() < deadline => {
                    std::thread::sleep(Duration::from_millis(20));
                }
                _ => {
                    // SAFETY: same pid, still not reaped.
                    unsafe {
                        libc::kill(pid, libc::SIGKILL);
                    }
                    let _ = child.wait();
                    break;
                }
            }
        }
        self.services[i].pid = 0;
        self.services[i].state = ServiceState::Stopped;
        self.services[i].restarts = 0;
        self.services[i].backoff_at = None;
        self.logger.info(&format!("service {name}: stopped"));
    }

    pub fn restart(&mut self, name: &str) -> Result<(), String> {
        let i = self
            .index(name)
            .ok_or_else(|| format!("unknown service: {name}"))?;
        if self.services[i].child.is_some() {
            self.stop_index(i);
        }
        self.start(name)
    }

    fn schedule_restart(&mut self, i: usize, failed: bool) {
        let name = self.services[i].spec.name.clone();
        let policy = self.services[i].spec.restart;
        let want = match policy {
            RestartPolicy::Never => false,
            RestartPolicy::OnFailure => failed,
            RestartPolicy::Always => true,
        };
        if !want {
            self.services[i].state = if failed {
                ServiceState::Failed
            } else {
                ServiceState::Stopped
            };
            return;
        }
        self.services[i].restarts += 1;
        if self.services[i].restarts > self.services[i].spec.max_restarts {
            self.logger
                .warn(&format!("service {name}: restart limit reached"));
            self.services[i].state = ServiceState::Failed;
            return;
        }
        let delay = Duration::from_millis(
            self.services[i]
                .spec
                .restart_delay_ms
                .saturating_mul(self.services[i].restarts as u64),
        );
        self.logger.info(&format!(
            "service {name}: restart #{} in {} ms",
            self.services[i].restarts,
            delay.as_millis()
        ));
        self.services[i].state = ServiceState::Backoff;
        self.services[i].backoff_at = Some(Instant::now() + delay);
    }

    fn on_exit(&mut self, i: usize, status: std::process::ExitStatus) {
        let name = self.services[i].spec.name.clone();
        let ok = status.success();
        self.logger.info(&format!(
            "service {name}: exited {}",
            status
                .code()
                .map(|c| format!("exit={c}"))
                .unwrap_or_else(|| "signal".to_string())
        ));
        if self.services[i]
            .started_at
            .map(|t| t.elapsed() >= Duration::from_secs(10))
            .unwrap_or(false)
        {
            self.services[i].restarts = 0;
        }
        if !ok {
            self.services[i].last_error = Some(format!("exited {status}"));
        }
        self.services[i].pid = 0;
        self.schedule_restart(i, !ok);
    }

    /// Reaps exited children, enforces timeouts and starts due backoffs.
    pub fn tick(&mut self) {
        let now = Instant::now();
        for i in 0..self.services.len() {
            if self.services[i].state == ServiceState::Running
                && self.services[i].spec.timeout_ms > 0
                && self.services[i]
                    .started_at
                    .map(|t| {
                        now.duration_since(t).as_millis() as u64 > self.services[i].spec.timeout_ms
                    })
                    .unwrap_or(false)
            {
                let pid = self.services[i].pid;
                self.logger.warn(&format!(
                    "service {}: timeout, SIGTERM",
                    self.services[i].spec.name
                ));
                // SAFETY: pid belongs to our child.
                unsafe {
                    libc::kill(pid, libc::SIGTERM);
                }
                self.services[i].last_error = Some("timeout".into());
            }
            let exited = match self.services[i].child.as_mut() {
                Some(child) => match child.try_wait() {
                    Ok(Some(status)) => Some(Ok(status)),
                    Ok(None) => None,
                    Err(e) => Some(Err(e)),
                },
                None => None,
            };
            match exited {
                Some(Ok(status)) => {
                    self.services[i].child = None;
                    self.on_exit(i, status);
                }
                Some(Err(e)) => {
                    self.logger.error(&format!(
                        "service {}: wait failed: {e}",
                        self.services[i].spec.name
                    ));
                    self.services[i].child = None;
                    self.services[i].state = ServiceState::Failed;
                }
                None => {}
            }
            if self.services[i].state == ServiceState::Backoff
                && self.services[i]
                    .backoff_at
                    .map(|t| t <= now)
                    .unwrap_or(false)
            {
                self.spawn(i);
            }
        }
    }

    /// Stops everything in reverse start order, then syncs filesystems.
    pub fn shutdown(&mut self) {
        self.logger.info("service manager shutting down");
        for i in self.order.clone().into_iter().rev() {
            self.stop_index(i);
        }
        // SAFETY: sync flushes filesystems; no arguments.
        unsafe {
            libc::sync();
        }
        self.logger.info("all services stopped, filesystems synced");
    }

    pub fn running(&self) -> usize {
        self.services
            .iter()
            .filter(|s| s.state == ServiceState::Running)
            .count()
    }

    pub fn critical_failed(&self) -> bool {
        self.services
            .iter()
            .any(|s| s.spec.critical && s.state == ServiceState::Failed)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use nova_logging::Level;

    fn spec(name: &str, exec: &str, after: &[&str]) -> ServiceSpec {
        ServiceSpec {
            name: name.into(),
            exec: exec.into(),
            args: vec![],
            after: after.iter().map(|s| s.to_string()).collect(),
            restart: RestartPolicy::Never,
            critical: false,
            max_restarts: 2,
            restart_delay_ms: 10,
            timeout_ms: 0,
        }
    }

    fn manager(specs: Vec<ServiceSpec>) -> Manager {
        Manager::new(Logger::new(Level::Error), specs, Duration::from_millis(300)).unwrap()
    }

    #[test]
    fn parses_the_shell_service() {
        let c = Config::parse(
            "[service]\nname = \"nova-shell\"\nexec = \"/usr/bin/nova-shell\"\nrestart = \"always\"\n",
        )
        .unwrap();
        let s = ServiceSpec::from_config(&c, "service").unwrap();
        assert_eq!(s.name, "nova-shell");
        assert_eq!(s.restart, RestartPolicy::Always);
    }

    #[test]
    fn validates_required_fields() {
        let c = Config::parse("[service]\nname = \"x\"\n").unwrap();
        assert!(ServiceSpec::from_config(&c, "service").is_err());
        let c = Config::parse("[service]\nname = \"x\"\nexec = \"rel\"\n").unwrap();
        assert!(ServiceSpec::from_config(&c, "service").is_err());
        let c =
            Config::parse("[service]\nname = \"x\"\nexec = \"/bin/x\"\nrestart = \"sometimes\"\n")
                .unwrap();
        assert!(ServiceSpec::from_config(&c, "service").is_err());
    }

    #[test]
    fn orders_dependencies() {
        let specs = vec![
            spec("ui", "/bin/true", &["dbus"]),
            spec("dbus", "/bin/true", &[]),
            spec("shell", "/bin/true", &["ui"]),
        ];
        let order = order(&specs).unwrap();
        let pos = |n: &str| order.iter().position(|&i| specs[i].name == n).unwrap();
        assert!(pos("dbus") < pos("ui"));
        assert!(pos("ui") < pos("shell"));
    }

    #[test]
    fn rejects_cycles_unknown_and_duplicates() {
        assert!(order(&[
            spec("a", "/bin/true", &["b"]),
            spec("b", "/bin/true", &["a"])
        ])
        .is_err());
        assert!(order(&[spec("a", "/bin/true", &["nope"])]).is_err());
        assert!(order(&[spec("a", "/bin/true", &[]), spec("a", "/bin/true", &[])]).is_err());
    }

    #[test]
    fn starts_stops_and_reports() {
        let mut m = manager(vec![spec("sleeper", "/bin/sleep", &[])]);
        m.services[0].spec.args = vec!["0.4".into()];
        m.start("sleeper").unwrap();
        assert_eq!(m.status("sleeper").unwrap().state, "running");
        m.stop("sleeper").unwrap();
        assert_eq!(m.status("sleeper").unwrap().state, "stopped");
        assert!(m.start("nope").is_err());
    }

    #[test]
    fn enforces_dependency_at_start() {
        let mut m = manager(vec![
            spec("a", "/bin/sleep", &["b"]),
            spec("b", "/bin/sleep", &[]),
        ]);
        m.services[0].spec.args = vec!["0.4".into()];
        m.services[1].spec.args = vec!["0.4".into()];
        assert!(m.start("a").is_err());
        m.start("b").unwrap();
        m.start("a").unwrap();
        m.shutdown();
    }

    #[test]
    fn restart_limit_marks_failed() {
        let mut m = manager(vec![spec("bad", "/bin/false", &[])]);
        m.services[0].spec.restart = RestartPolicy::OnFailure;
        m.start("bad").unwrap();
        for _ in 0..40 {
            m.tick();
            std::thread::sleep(Duration::from_millis(15));
            if m.services[0].state == ServiceState::Failed {
                break;
            }
        }
        assert_eq!(m.services[0].state, ServiceState::Failed);
    }

    #[test]
    fn timeout_is_a_failure() {
        let mut m = manager(vec![spec("slow", "/bin/sleep", &[])]);
        m.services[0].spec.args = vec!["2".into()];
        m.services[0].spec.timeout_ms = 50;
        m.services[0].spec.restart = RestartPolicy::Never;
        m.start("slow").unwrap();
        for _ in 0..60 {
            m.tick();
            std::thread::sleep(Duration::from_millis(20));
            if m.services[0].state != ServiceState::Running {
                break;
            }
        }
        assert_ne!(m.services[0].state, ServiceState::Running);
    }
}
