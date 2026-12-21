//! Service supervision for `nova-init`.
//!
//! Phase C supervises a declared set of services with dependency ordering,
//! restart policy, backoff, a critical-service recovery hook and orderly
//! shutdown. It deliberately does not expose a control socket yet: the
//! service manager daemon (phase D) owns that.
//!
//! Reaping goes through `waitpid(-1)` because PID 1 also inherits orphaned
//! children it did not spawn itself. Known pids are matched back to their
//! service; anything else is an orphan and is just reaped and logged.

use std::collections::{BTreeMap, VecDeque};
use std::process::{Child, Command};
use std::time::{Duration, Instant};

use nova_config::Config;
use nova_logging::Logger;

use crate::signals;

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
}

#[derive(Debug, Clone)]
pub struct ServiceSpec {
    pub name: String,
    pub exec: String,
    pub args: Vec<String>,
    pub env: Vec<String>,
    pub after: Vec<String>,
    pub restart: RestartPolicy,
    pub critical: bool,
    pub max_restarts: u32,
    pub restart_delay_ms: u64,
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
    fn from_config(c: &Config, name: &str) -> Result<Self, String> {
        let section = format!("service.{name}");
        let exec = c
            .get(&section, "exec")
            .ok_or_else(|| format!("{section}.exec is required"))?
            .to_string();
        if !exec.starts_with('/') {
            return Err(format!("{section}.exec must be absolute"));
        }
        let restart_s = c.get(&section, "restart").unwrap_or("on-failure");
        let restart = RestartPolicy::parse(restart_s)
            .ok_or_else(|| format!("{section}.restart: unknown value {restart_s}"))?;
        Ok(ServiceSpec {
            name: name.to_string(),
            exec,
            args: c.get(&section, "args").map(split_list).unwrap_or_default(),
            env: c.get(&section, "env").map(split_list).unwrap_or_default(),
            after: c.get(&section, "after").map(split_list).unwrap_or_default(),
            restart,
            critical: c.get_bool(&section, "critical").unwrap_or(false),
            max_restarts: c
                .get_i64(&section, "max_restarts")
                .unwrap_or(5)
                .clamp(0, 1000) as u32,
            restart_delay_ms: c
                .get_i64(&section, "restart_delay_ms")
                .unwrap_or(500)
                .clamp(0, 60000) as u64,
        })
    }
}

pub fn load_specs(c: &Config) -> Result<Vec<ServiceSpec>, String> {
    let mut names = Vec::new();
    for key in c.keys() {
        if let Some(rest) = key.strip_prefix("service.") {
            if let Some((name, _field)) = rest.rsplit_once('.') {
                if !names.iter().any(|n| n == name) {
                    names.push(name.to_string());
                }
            }
        }
    }
    names.sort();
    names
        .iter()
        .map(|n| ServiceSpec::from_config(c, n))
        .collect()
}

/// Topological order using `after` edges (Kahn). Unknown dependencies and
/// cycles are hard errors: silently ignoring them would start services in
/// the wrong order.
pub fn order(specs: &[ServiceSpec]) -> Result<Vec<usize>, String> {
    let mut index = BTreeMap::new();
    for (i, s) in specs.iter().enumerate() {
        index.insert(s.name.as_str(), i);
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

#[derive(Debug)]
enum State {
    Pending,
    Running,
    Backoff { at: Instant },
    Stopped,
    Failed,
}

struct Service {
    spec: ServiceSpec,
    child: Option<Child>,
    pid: libc::pid_t,
    state: State,
    started_at: Option<Instant>,
    restarts: u32,
}

pub struct Supervisor {
    logger: Logger,
    services: Vec<Service>,
    order: Vec<usize>,
    recovery: Option<String>,
    recovery_child: Option<Child>,
    recovery_done: bool,
    shutdown_timeout: Duration,
    stopping: bool,
}

impl Supervisor {
    pub fn new(
        logger: Logger,
        specs: Vec<ServiceSpec>,
        recovery: Option<String>,
        shutdown_timeout: Duration,
    ) -> Result<Self, String> {
        let order = order(&specs)?;
        let services = specs
            .into_iter()
            .map(|spec| Service {
                spec,
                child: None,
                pid: 0,
                state: State::Pending,
                started_at: None,
                restarts: 0,
            })
            .collect();
        Ok(Supervisor {
            logger,
            services,
            order,
            recovery,
            recovery_child: None,
            recovery_done: false,
            shutdown_timeout,
            stopping: false,
        })
    }

    pub fn service_count(&self) -> usize {
        self.services.len()
    }

    fn start(&mut self, i: usize) {
        if !matches!(
            self.services[i].state,
            State::Pending | State::Backoff { .. }
        ) {
            return;
        }
        let name = self.services[i].spec.name.clone();
        let exec = self.services[i].spec.exec.clone();
        let args = self.services[i].spec.args.clone();
        let mut cmd = Command::new(&exec);
        cmd.args(&args);
        for pair in &self.services[i].spec.env {
            if let Some((k, v)) = pair.split_once('=') {
                cmd.env(k, v);
            }
        }
        // Persist service output where it survives a reboot/hang: /opt when
        // userdata is mounted, otherwise the ramfs log directory.
        let logdir = if std::path::Path::new("/opt/state").is_dir() {
            "/opt/state/services"
        } else {
            "/var/log/services"
        };
        let _ = std::fs::create_dir_all(logdir);
        if let Ok(f) = std::fs::OpenOptions::new()
            .create(true)
            .append(true)
            .open(format!("{logdir}/{name}.log"))
        {
            if let Ok(clone) = f.try_clone() {
                cmd.stdout(std::process::Stdio::from(clone));
            }
            cmd.stderr(std::process::Stdio::from(f));
        }
        match cmd.spawn() {
            Ok(child) => {
                let pid = child.id() as libc::pid_t;
                self.services[i].pid = pid;
                self.services[i].child = Some(child);
                self.services[i].state = State::Running;
                self.services[i].started_at = Some(Instant::now());
                self.logger
                    .info(&format!("service {name}: start pid={pid} exec={exec}"));
            }
            Err(e) => {
                self.logger
                    .error(&format!("service {name}: spawn failed: {e}"));
                self.services[i].state = State::Failed;
                if self.services[i].spec.critical {
                    self.recovery(&format!("{name}: spawn failed"));
                }
            }
        }
    }

    fn recovery(&mut self, reason: &str) {
        if let Some(cmd) = self.recovery.clone() {
            if self.recovery_child.is_none() {
                self.logger
                    .error(&format!("critical failure ({reason}) -> recovery {cmd}"));
                match Command::new(&cmd).spawn() {
                    Ok(child) => self.recovery_child = Some(child),
                    Err(e) => self.logger.error(&format!("recovery spawn failed: {e}")),
                }
            }
        } else {
            self.logger.error(&format!(
                "critical failure ({reason}) without recovery command"
            ));
        }
    }

    /// Reaps every exited child, known or orphaned.
    fn reap(&mut self) {
        loop {
            let mut status: libc::c_int = 0;
            // SAFETY: waitpid with a valid status pointer; WNOHANG never blocks.
            let pid = unsafe { libc::waitpid(-1, &mut status, libc::WNOHANG) };
            if pid <= 0 {
                break;
            }
            if let Some(i) = self
                .services
                .iter()
                .position(|s| s.pid == pid && s.child.is_some())
            {
                if let Some(child) = self.services[i].child.take() {
                    // waitpid already reaped it: forget the handle so std can
                    // never wait on the same pid again.
                    std::mem::forget(child);
                }
                self.on_exit(i, status);
            } else if let Some(child) = self.recovery_child.as_mut() {
                if child.id() as libc::pid_t == pid {
                    self.recovery_child = None;
                    self.recovery_done = true;
                    self.logger.info("recovery command exited");
                } else {
                    self.logger.debug(&format!("reaped orphan pid={pid}"));
                }
            } else {
                self.logger.debug(&format!("reaped orphan pid={pid}"));
            }
        }
    }

    fn on_exit(&mut self, i: usize, status: libc::c_int) {
        let name = self.services[i].spec.name.clone();
        // SAFETY: WIFEXITED/WEXITSTATUS are plain macros over the status int.
        let (ok, desc) = {
            if libc::WIFEXITED(status) {
                let code = libc::WEXITSTATUS(status);
                (code == 0, format!("exit={code}"))
            } else if libc::WIFSIGNALED(status) {
                (false, format!("signal={}", libc::WTERMSIG(status)))
            } else {
                (false, "unknown".to_string())
            }
        };
        self.logger.info(&format!("service {name}: exited {desc}"));
        let ran_long = self.services[i]
            .started_at
            .map(|t| t.elapsed() >= Duration::from_secs(10))
            .unwrap_or(false);
        if ran_long {
            self.services[i].restarts = 0;
        }
        self.services[i].pid = 0;
        if self.stopping {
            // No restart policy applies while the supervisor is going down.
            self.services[i].state = State::Stopped;
            return;
        }
        let policy = self.services[i].spec.restart;
        let restart = match policy {
            RestartPolicy::Never => false,
            RestartPolicy::OnFailure => !ok,
            RestartPolicy::Always => true,
        };
        if !restart {
            self.services[i].state = if ok { State::Stopped } else { State::Failed };
            if !ok && self.services[i].spec.critical {
                self.recovery(&format!("{name} {desc}"));
            }
            return;
        }
        self.services[i].restarts += 1;
        if self.services[i].restarts > self.services[i].spec.max_restarts {
            self.logger
                .warn(&format!("service {name}: restart limit reached"));
            self.services[i].state = State::Failed;
            if self.services[i].spec.critical {
                self.recovery(&format!("{name} restart limit"));
            }
            return;
        }
        let count = self.services[i].restarts;
        let delay = Duration::from_millis(
            self.services[i]
                .spec
                .restart_delay_ms
                .saturating_mul(count as u64),
        );
        self.logger.info(&format!(
            "service {name}: restart #{count} in {} ms",
            delay.as_millis()
        ));
        self.services[i].state = State::Backoff {
            at: Instant::now() + delay,
        };
    }

    fn tick(&mut self) {
        let now = Instant::now();
        let due: Vec<usize> = self
            .services
            .iter()
            .enumerate()
            .filter(|(_, s)| matches!(s.state, State::Backoff { at, .. } if at <= now))
            .map(|(i, _)| i)
            .collect();
        for i in due {
            self.start(i);
        }
    }

    fn running(&self) -> usize {
        self.services
            .iter()
            .filter(|s| matches!(s.state, State::Running))
            .count()
    }

    fn critical_failed(&self) -> bool {
        self.services
            .iter()
            .any(|s| s.spec.critical && matches!(s.state, State::Failed))
    }

    fn stop_all(&mut self) {
        self.stopping = true;
        self.logger
            .info(&format!("stopping {} service(s)", self.running()));
        for s in &self.services {
            if matches!(s.state, State::Running) && s.pid > 0 {
                // SAFETY: kill with a pid we spawned and still own.
                unsafe {
                    libc::kill(s.pid, libc::SIGTERM);
                }
            }
        }
        let deadline = Instant::now() + self.shutdown_timeout;
        while Instant::now() < deadline && self.running() > 0 {
            self.reap();
            std::thread::sleep(Duration::from_millis(20));
        }
        for s in &self.services {
            if matches!(s.state, State::Running) && s.pid > 0 {
                self.logger
                    .warn(&format!("service {}: SIGKILL", s.spec.name));
                // SAFETY: same as above.
                unsafe {
                    libc::kill(s.pid, libc::SIGKILL);
                }
            }
        }
        for _ in 0..50 {
            self.reap();
            if self.running() == 0 {
                break;
            }
            std::thread::sleep(Duration::from_millis(10));
        }
        // SAFETY: sync flushes filesystems before power loss; no arguments.
        unsafe {
            libc::sync();
        }
        self.logger.info("services stopped, filesystems synced");
    }

    /// Runs until `exit_after` (tests), a shutdown signal or a recovery exit.
    /// Returns the process exit code; never reboots when not PID 1.
    pub fn run(&mut self, exit_after: Option<Duration>) -> i32 {
        let start = Instant::now();
        self.logger.info(&format!(
            "Nova Init supervising {} services",
            self.service_count()
        ));
        for i in self.order.clone() {
            self.start(i);
        }
        loop {
            if let Some(limit) = exit_after {
                if start.elapsed() >= limit {
                    self.logger.info("test deadline reached");
                    self.stop_all();
                    return 0;
                }
            }
            if signals::take_term() || signals::take_int() {
                self.logger.info("shutdown requested by signal");
                self.stop_all();
                return 0;
            }
            if signals::take_chld() {
                self.reap();
            }
            self.tick();
            if self.recovery_done {
                self.logger.info("recovery exited, shutting down");
                self.stop_all();
                return 1;
            }
            if self.recovery.is_none() && self.critical_failed() {
                self.logger
                    .error("critical service failed without recovery command");
                self.stop_all();
                return 1;
            }
            std::thread::sleep(Duration::from_millis(40));
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn spec(name: &str, after: &[&str]) -> ServiceSpec {
        ServiceSpec {
            name: name.into(),
            exec: "/bin/true".into(),
            args: vec![],
            env: vec![],
            after: after.iter().map(|s| s.to_string()).collect(),
            restart: RestartPolicy::Never,
            critical: false,
            max_restarts: 3,
            restart_delay_ms: 10,
        }
    }

    #[test]
    fn orders_dependencies() {
        let specs = vec![
            spec("ui", &["dbus"]),
            spec("dbus", &[]),
            spec("shell", &["ui"]),
        ];
        let order = order(&specs).unwrap();
        let pos = |n: &str| order.iter().position(|&i| specs[i].name == n).unwrap();
        assert!(pos("dbus") < pos("ui"));
        assert!(pos("ui") < pos("shell"));
    }

    #[test]
    fn rejects_cycles_and_unknown_deps() {
        let specs = vec![spec("a", &["b"]), spec("b", &["a"])];
        assert!(order(&specs).is_err());
        let specs = vec![spec("a", &["nope"])];
        assert!(order(&specs).is_err());
    }

    #[test]
    fn loads_specs_from_config() {
        let c = Config::parse(
            "[service.a]\nexec = \"/bin/true\"\n[service.b]\nexec = \"/bin/false\"\nafter = \"a\"\ncritical = true\n",
        )
        .unwrap();
        let specs = load_specs(&c).unwrap();
        assert_eq!(specs.len(), 2);
        assert_eq!(specs[0].name, "a");
        assert!(specs[1].critical);
        assert_eq!(specs[1].after, vec!["a"]);
    }
}
