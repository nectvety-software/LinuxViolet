//! Producer client for the system media-session daemon (`/run/nova-media.sock`).
//!
//! The browser publishes HTML5 audio/video state and metadata so the shell's
//! Control Center can show the now-playing card while a web page is playing.

use std::io::{ErrorKind, Read, Write};
use std::net::Shutdown;
use std::os::unix::net::UnixStream;
use std::time::Duration;

fn socket_path() -> String {
    std::env::var("NV_MEDIA_SOCKET").unwrap_or_else(|_| "/run/nova-media.sock".to_string())
}

fn clean(s: &str, max: usize) -> String {
    let mut out = String::new();
    for ch in s.chars() {
        if out.len() + ch.len_utf8() > max {
            break;
        }
        if ch == '\n' || ch == '\r' || ch == '\t' || (ch as u32) < 0x20 {
            out.push(' ');
        } else {
            out.push(ch);
        }
    }
    out
}

pub struct MediaSession {
    stream: UnixStream,
    buf: Vec<u8>,
    dead: bool,
}

impl MediaSession {
    pub fn open(app: &str) -> Option<MediaSession> {
        let mut stream = UnixStream::connect(socket_path()).ok()?;
        let _ = stream.set_read_timeout(Some(Duration::from_millis(400)));
        let _ = stream.set_write_timeout(Some(Duration::from_millis(400)));
        stream
            .write_all(format!("HELLO PRODUCER {}\n", clean(app, 48)).as_bytes())
            .ok()?;
        let mut reply = Vec::new();
        let mut b = [0u8; 1];
        loop {
            match stream.read(&mut b) {
                Ok(0) => return None,
                Ok(_) => {
                    if b[0] == b'\n' {
                        break;
                    }
                    reply.push(b[0]);
                    if reply.len() > 128 {
                        return None;
                    }
                }
                Err(_) => return None,
            }
        }
        if !reply.starts_with(b"OK") {
            return None;
        }
        let _ = stream.set_nonblocking(true);
        let mut s = MediaSession {
            stream,
            buf: Vec::new(),
            dead: false,
        };
        s.actions("play,pause");
        Some(s)
    }

    fn send(&mut self, line: &str) {
        if self.dead {
            return;
        }
        let data = format!("{}\n", line);
        if let Err(e) = self.stream.write_all(data.as_bytes()) {
            if e.kind() != ErrorKind::WouldBlock {
                self.dead = true;
            }
        }
    }

    pub fn meta(&mut self, key: &str, value: &str) {
        self.send(&format!("META {} {}", key, clean(value, 240)));
    }

    pub fn dur_ms(&mut self, ms: i64) {
        self.send(&format!("META dur {}", ms.max(0)));
    }

    pub fn state(&mut self, state: &str, pos_ms: i64) {
        if self.dead {
            return;
        }
        self.send(&format!("POS {} 0", pos_ms.max(0)));
        self.send(&format!("STATE {}", state));
    }

    pub fn actions(&mut self, csv: &str) {
        self.send(&format!("ACTIONS {}", csv));
    }

    /// Drain queued commands; the card is read-only today, draining keeps the
    /// socket healthy and avoids stale command buffers across suspends.
    pub fn poll_cmds(&mut self) -> Vec<String> {
        if self.dead {
            return Vec::new();
        }
        let mut tmp = [0u8; 512];
        loop {
            match self.stream.read(&mut tmp) {
                Ok(0) => {
                    self.dead = true;
                    break;
                }
                Ok(n) => {
                    self.buf.extend_from_slice(&tmp[..n]);
                    if self.buf.len() > 4096 {
                        self.buf.clear();
                    }
                }
                Err(e) if e.kind() == ErrorKind::WouldBlock => break,
                Err(e) if e.kind() == ErrorKind::Interrupted => continue,
                Err(_) => {
                    self.dead = true;
                    break;
                }
            }
        }
        let mut out = Vec::new();
        while let Some(pos) = self.buf.iter().position(|&c| c == b'\n') {
            let line: Vec<u8> = self.buf.drain(..=pos).collect();
            let text = String::from_utf8_lossy(&line[..line.len() - 1]);
            if let Some(cmd) = text.trim().strip_prefix("CMD ") {
                if !cmd.trim().is_empty() {
                    out.push(cmd.trim().to_string());
                }
            }
        }
        out
    }

    pub fn is_dead(&self) -> bool {
        self.dead
    }

    pub fn close(&mut self) {
        if !self.dead {
            self.dead = true;
            let _ = self.stream.set_nonblocking(false);
            let _ = self.stream.set_write_timeout(Some(Duration::from_millis(100)));
            let _ = self.stream.write_all(b"CLOSE\n");
        }
        let _ = self.stream.shutdown(Shutdown::Both);
    }
}

impl Drop for MediaSession {
    fn drop(&mut self) {
        self.close();
    }
}
