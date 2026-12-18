//! Chromium engine control: lifecycle, HTTP target discovery and a small
//! DevTools-protocol client over WebSocket (no external websocket crate).

use serde_json::{json, Value};
use std::collections::HashMap;
use std::io::{Read, Write};
use std::net::{SocketAddr, TcpStream};
use std::os::unix::process::CommandExt;
use std::process::{Command, Stdio};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::mpsc::{channel, Receiver, Sender};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::{Duration, Instant};

extern "C" {
    fn close(fd: i32) -> i32;
}

pub const PORT: u16 = 9222;
pub const CHROOT: &str = "/opt/chromeroot";

#[derive(Clone, Debug)]
pub enum EngEvent {
    Frame {
        tab: u64,
        jpeg: Vec<u8>,
    },
    Nav {
        tab: u64,
        url: String,
    },
    Load {
        tab: u64,
    },
    Loading {
        tab: u64,
        on: bool,
    },
    Closed {
        tab: u64,
    },
    Dialog {
        tab: u64,
        text: String,
    },
    Info {
        tab: u64,
        msg: String,
    },
    /// Result of a background image download from the context sheet.
    Download {
        name: String,
        ok: bool,
    },
    /// Chromium started a page download (`Page.downloadWillBegin`).
    DownloadBegin {
        tab: u64,
        guid: String,
        url: String,
        filename: String,
    },
    /// Chromium download progress/state (`Page.downloadProgress`).
    DownloadProgress {
        tab: u64,
        guid: String,
        total: u64,
        received: u64,
        state: String,
        path: String,
    },
    /// Result of an asynchronous QEAF package installation started from the
    /// browser Downloads sheet (qeaf-install). Shows a success/error screen.
    InstallResult {
        ok: bool,
        code: String,
        message: String,
        name: String,
    },
}

fn find_addr(port: u16) -> Option<SocketAddr> {
    format!("127.0.0.1:{}", port).parse().ok()
}

fn connect(port: u16, timeout: Duration) -> Result<TcpStream, String> {
    let addr = find_addr(port).ok_or("no addr")?;
    let s = TcpStream::connect_timeout(&addr, timeout).map_err(|e| e.to_string())?;
    let _ = s.set_read_timeout(Some(Duration::from_secs(30)));
    let _ = s.set_write_timeout(Some(Duration::from_secs(5)));
    let _ = s.set_nodelay(true);
    Ok(s)
}

pub fn http(port: u16, method: &str, path: &str) -> Result<Value, String> {
    let mut s = connect(port, Duration::from_secs(2))?;
    let _ = s.set_read_timeout(Some(Duration::from_secs(3)));
    let req = format!(
        "{} {} HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\nContent-Length: 0\r\n\r\n",
        method, path
    );
    s.write_all(req.as_bytes()).map_err(|e| e.to_string())?;
    let mut buf: Vec<u8> = Vec::new();
    let mut tmp = [0u8; 4096];
    let mut head_end: Option<usize> = None;
    let mut want: Option<usize> = None;
    loop {
        match s.read(&mut tmp) {
            Ok(0) => break,
            Ok(n) => {
                buf.extend_from_slice(&tmp[..n]);
                if head_end.is_none() {
                    if let Some(i) = buf.windows(4).position(|w| w == b"\r\n\r\n") {
                        head_end = Some(i);
                        let head = String::from_utf8_lossy(&buf[..i]).to_lowercase();
                        for line in head.lines() {
                            if let Some(v) = line.strip_prefix("content-length:") {
                                want = v.trim().parse::<usize>().ok();
                            }
                        }
                    }
                }
                if let (Some(i), Some(nl)) = (head_end, want) {
                    if buf.len() >= i + 4 + nl {
                        break;
                    }
                }
            }
            Err(e) => {
                let timed = matches!(
                    e.kind(),
                    std::io::ErrorKind::WouldBlock | std::io::ErrorKind::TimedOut
                );
                if timed && head_end.is_some() {
                    break;
                }
                if timed {
                    return Err("http timeout".into());
                }
                return Err(e.to_string());
            }
        }
    }
    let split = head_end.ok_or("bad http")?;
    let body = &buf[split + 4..];
    serde_json::from_slice(body).map_err(|e| format!("json: {}", e))
}

pub fn ready() -> bool {
    http(PORT, "GET", "/json/version").is_ok()
}

fn chromium_cmd() -> String {
    format!(
        "M={m}; mkdir -p $M/proc $M/sys $M/dev $M/dev/shm $M/tmp $M/opt/state; \
         chmod 1777 $M/tmp $M/dev/shm; \
         mountpoint -q $M/proc || mount -t proc proc $M/proc; \
         mountpoint -q $M/sys || mount --bind /sys $M/sys; \
         mountpoint -q $M/dev || mount --bind /dev $M/dev; \
         mountpoint -q $M/opt/state || mount --bind /opt/state $M/opt/state; \
         mountpoint -q $M/dev/shm || mount -t tmpfs -o size=192m tmpfs $M/dev/shm; \
         [ -r /etc/resolv.conf ] && cp /etc/resolv.conf $M/etc/resolv.conf 2>/dev/null; \
         [ -r /etc/asound.conf ] && cp /etc/asound.conf $M/etc/asound.conf 2>/dev/null; \
         mkdir -p $M/root/nova-profile; \
         exec chroot $M /usr/bin/chromium \
           --headless=new --no-sandbox --disable-gpu --disable-dev-shm-usage \
           --alsa-output-device=default \
           --autoplay-policy=no-user-gesture-required \
           --allow-file-access-from-files \
           --disable-breakpad --disable-sync --no-first-run --no-default-browser-check \
           --disable-background-networking --disable-component-update \
           --hide-scrollbars --force-device-scale-factor=1 \
           --window-size=1080,2200 \
           --lang=vi --accept-lang=vi-VN,vi,en-US,en \
           --remote-debugging-address=127.0.0.1 --remote-debugging-port={p} \
           --user-data-dir=/root/nova-profile about:blank",
        m = CHROOT,
        p = PORT
    )
}

/// Make sure a headless Chromium is listening on the CDP port.
pub fn ensure() -> Result<(), String> {
    if ready() {
        return Ok(());
    }
    let _ = Command::new("sh")
        .arg("-c")
        .arg("pkill -x chromium 2>/dev/null; sleep 1")
        .status();
    std::fs::create_dir_all("/opt/state/nova-browser").ok();
    let log = std::fs::OpenOptions::new()
        .create(true)
        .append(true)
        .open("/tmp/nova-chrome.log")
        .map_err(|e| e.to_string())?;
    let log2 = log.try_clone().map_err(|e| e.to_string())?;
    let mut cmd = Command::new("sh");
    cmd.arg("-c")
        .arg(chromium_cmd())
        .stdin(Stdio::null())
        .stdout(Stdio::from(log))
        .stderr(Stdio::from(log2));
    unsafe {
        // Chromium must not inherit the browser's DRM/event fds, or the
        // shell can never take DRM master back after the app exits.
        cmd.pre_exec(|| {
            for fd in 3..1024 {
                close(fd);
            }
            Ok(())
        });
    }
    let child = cmd.spawn();
    match child {
        Ok(_) => {}
        Err(e) => return Err(format!("spawn: {}", e)),
    }
    let t0 = Instant::now();
    while t0.elapsed() < Duration::from_secs(120) {
        if ready() {
            return Ok(());
        }
        thread::sleep(Duration::from_millis(300));
    }
    Err("Chromium did not start (xem /tmp/nova-chrome.log)".into())
}

pub fn new_target() -> Result<String, String> {
    let v = http(PORT, "PUT", "/json/new?about:blank")?;
    v.get("id")
        .and_then(|x| x.as_str())
        .map(|s| s.to_string())
        .ok_or_else(|| "no target id".into())
}

pub fn close_target(id: &str) {
    let _ = http(PORT, "GET", &format!("/json/close/{}", id));
}

pub fn activate(id: &str) {
    let _ = http(PORT, "GET", &format!("/json/activate/{}", id));
}

pub fn list_targets() -> Vec<Value> {
    match http(PORT, "GET", "/json/list") {
        Ok(Value::Array(a)) => a,
        _ => Vec::new(),
    }
}

// ---------------- websocket ----------------

const B64: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

pub fn b64_encode(data: &[u8]) -> String {
    let mut out = String::new();
    for chunk in data.chunks(3) {
        let b = [
            chunk[0],
            *chunk.get(1).unwrap_or(&0),
            *chunk.get(2).unwrap_or(&0),
        ];
        let n = ((b[0] as u32) << 16) | ((b[1] as u32) << 8) | b[2] as u32;
        out.push(B64[(n >> 18) as usize & 63] as char);
        out.push(B64[(n >> 12) as usize & 63] as char);
        out.push(if chunk.len() > 1 {
            B64[(n >> 6) as usize & 63] as char
        } else {
            '='
        });
        out.push(if chunk.len() > 2 {
            B64[n as usize & 63] as char
        } else {
            '='
        });
    }
    out
}

pub fn b64_decode(s: &str) -> Option<Vec<u8>> {
    let mut table = [255u8; 256];
    for (i, c) in B64.iter().enumerate() {
        table[*c as usize] = i as u8;
    }
    let mut out = Vec::with_capacity(s.len() * 3 / 4);
    let mut acc = 0u32;
    let mut nbits = 0u32;
    for c in s.bytes() {
        if c == b'=' || c == b'\r' || c == b'\n' {
            continue;
        }
        let v = table[c as usize];
        if v == 255 {
            continue;
        }
        acc = (acc << 6) | v as u32;
        nbits += 6;
        if nbits >= 8 {
            nbits -= 8;
            out.push(((acc >> nbits) & 0xff) as u8);
        }
    }
    Some(out)
}

fn handshake(mut s: TcpStream, path: &str) -> Result<TcpStream, String> {
    let key = b64_encode(b"novabrowser-key!!");
    let req = format!(
        "GET {} HTTP/1.1\r\nHost: 127.0.0.1:{}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n\
         Sec-WebSocket-Key: {}\r\nSec-WebSocket-Version: 13\r\n\r\n",
        path, PORT, key
    );
    s.write_all(req.as_bytes()).map_err(|e| e.to_string())?;
    let mut buf = Vec::new();
    let mut tmp = [0u8; 1024];
    while !buf.windows(4).any(|w| w == b"\r\n\r\n") {
        let n = s.read(&mut tmp).map_err(|e| e.to_string())?;
        if n == 0 {
            return Err("ws closed".into());
        }
        buf.extend_from_slice(&tmp[..n]);
        if buf.len() > 8192 {
            return Err("ws header too big".into());
        }
    }
    let head = String::from_utf8_lossy(&buf);
    if !head.lines().next().unwrap_or("").contains("101") {
        return Err("ws upgrade refused".into());
    }
    Ok(s)
}

fn send_frame(s: &mut TcpStream, opcode: u8, data: &[u8]) -> Result<(), String> {
    let mut hdr = Vec::with_capacity(14);
    hdr.push(0x80 | opcode);
    let n = data.len();
    let mask: [u8; 4] = [0x51, 0x4e, 0x4f, 0x56];
    if n < 126 {
        hdr.push(0x80 | n as u8);
    } else if n < 65536 {
        hdr.push(0x80 | 126);
        hdr.extend_from_slice(&(n as u16).to_be_bytes());
    } else {
        hdr.push(0x80 | 127);
        hdr.extend_from_slice(&(n as u64).to_be_bytes());
    }
    hdr.extend_from_slice(&mask);
    let mut body = Vec::with_capacity(n);
    for (i, b) in data.iter().enumerate() {
        body.push(b ^ mask[i % 4]);
    }
    s.write_all(&hdr).map_err(|e| e.to_string())?;
    s.write_all(&body).map_err(|e| e.to_string())?;
    s.flush().ok();
    Ok(())
}

fn read_exact_buf(s: &mut TcpStream, n: usize) -> Result<Vec<u8>, String> {
    let mut v = vec![0u8; n];
    s.read_exact(&mut v).map_err(|e| e.to_string())?;
    Ok(v)
}

/// Read one complete message (handles fragmentation, ping/pong).
fn read_message(s: &mut TcpStream, w: &Arc<Mutex<TcpStream>>) -> Result<(u8, Vec<u8>), String> {
    let mut assembled: Vec<u8> = Vec::new();
    let mut first_op = 0u8;
    loop {
        let h = read_exact_buf(s, 2)?;
        let fin = h[0] & 0x80 != 0;
        let op = h[0] & 0x0f;
        let masked = h[1] & 0x80 != 0;
        let mut len = (h[1] & 0x7f) as usize;
        if len == 126 {
            let b = read_exact_buf(s, 2)?;
            len = u16::from_be_bytes([b[0], b[1]]) as usize;
        } else if len == 127 {
            let b = read_exact_buf(s, 8)?;
            let mut a = [0u8; 8];
            a.copy_from_slice(&b);
            len = u64::from_be_bytes(a) as usize;
        }
        let mask = if masked {
            read_exact_buf(s, 4)?
        } else {
            Vec::new()
        };
        let mut payload = read_exact_buf(s, len)?;
        if masked {
            for i in 0..payload.len() {
                payload[i] ^= mask[i % 4];
            }
        }
        match op {
            0x9 => {
                if let Ok(mut wr) = w.lock() {
                    let _ = send_frame(&mut wr, 0xA, &payload);
                }
                continue;
            }
            0xA => continue,
            0x8 => return Err("ws close".into()),
            _ => {}
        }
        if op != 0 {
            first_op = op;
        }
        assembled.extend_from_slice(&payload);
        if fin {
            return Ok((first_op, assembled));
        }
    }
}

// ---------------- CDP connection ----------------

pub struct Conn {
    pub tab: u64,
    writer: Arc<Mutex<TcpStream>>,
    pending: Arc<Mutex<HashMap<u64, Sender<Value>>>>,
    next: AtomicU64,
    open: Arc<AtomicBool>,
}

pub struct TabConn {
    pub id: String,
    pub conn: Arc<Conn>,
}

impl Conn {
    pub fn connect(tab: u64, target_id: &str, tx: Sender<EngEvent>) -> Result<TabConn, String> {
        let mut list = list_targets();
        let mut ws_url = String::new();
        for t in list.drain(..) {
            if t.get("id").and_then(|v| v.as_str()) == Some(target_id) {
                ws_url = t
                    .get("webSocketDebuggerUrl")
                    .and_then(|v| v.as_str())
                    .unwrap_or("")
                    .to_string();
            }
        }
        if ws_url.is_empty() {
            return Err("target not found".into());
        }
        let path = ws_url
            .find("/devtools/")
            .map(|i| ws_url[i..].to_string())
            .ok_or("bad ws url")?;
        let conn = Self::open(tab, &path, tx)?;
        Ok(TabConn {
            id: target_id.to_string(),
            conn,
        })
    }

    /// Browser-level endpoint: receives Browser.download* events and is the
    /// only endpoint that can issue Browser.cancelDownload.
    pub fn connect_browser(tx: Sender<EngEvent>) -> Result<Arc<Conn>, String> {
        let v = http(PORT, "GET", "/json/version")?;
        let ws_url = v
            .get("webSocketDebuggerUrl")
            .and_then(|x| x.as_str())
            .ok_or("no browser ws")?;
        let path = ws_url
            .find("/devtools/")
            .map(|i| ws_url[i..].to_string())
            .ok_or("bad ws url")?;
        Self::open(0, &path, tx)
    }

    fn open(tab: u64, path: &str, tx: Sender<EngEvent>) -> Result<Arc<Conn>, String> {
        let s = connect(PORT, Duration::from_secs(5))?;
        let s = handshake(s, path)?;
        let reader_s = s.try_clone().map_err(|e| e.to_string())?;
        let _ = reader_s.set_read_timeout(None);
        let writer = Arc::new(Mutex::new(s));
        let pending: Arc<Mutex<HashMap<u64, Sender<Value>>>> = Arc::new(Mutex::new(HashMap::new()));
        let open = Arc::new(AtomicBool::new(true));
        let conn = Arc::new(Conn {
            tab,
            writer: writer.clone(),
            pending: pending.clone(),
            next: AtomicU64::new(1),
            open: open.clone(),
        });

        let tx2 = tx.clone();
        let pending2 = pending.clone();
        let conn2 = conn.clone();
        thread::spawn(move || {
            let mut s = reader_s;
            loop {
                match read_message(&mut s, &writer) {
                    Ok((_op, data)) => {
                        let v: Value = match serde_json::from_slice(&data) {
                            Ok(v) => v,
                            Err(_) => continue,
                        };
                        if let Some(id) = v.get("id").and_then(|x| x.as_u64()) {
                            if let Some(tx) = pending2.lock().unwrap().remove(&id) {
                                let _ = tx.send(v);
                            }
                            continue;
                        }
                        let method = v.get("method").and_then(|x| x.as_str()).unwrap_or("");
                        let p = v.get("params").cloned().unwrap_or(json!({}));
                        match method {
                            "Page.screencastFrame" => {
                                if let Some(sid) = p.get("sessionId") {
                                    conn2.notify_raw(
                                        "Page.screencastFrameAck",
                                        json!({ "sessionId": sid }),
                                    );
                                }
                                if let Some(d) = p.get("data").and_then(|x| x.as_str()) {
                                    if let Some(jpeg) = b64_decode(d) {
                                        let _ = tx2.send(EngEvent::Frame { tab, jpeg });
                                    }
                                }
                            }
                            "Page.loadEventFired" => {
                                let _ = tx2.send(EngEvent::Load { tab });
                            }
                            "Page.frameNavigated" => {
                                if let Some(frame) = p.get("frame") {
                                    let parent = frame.get("parentId").and_then(|x| x.as_str());
                                    if parent.is_none() || parent == Some("") {
                                        if let Some(u) = frame.get("url").and_then(|x| x.as_str()) {
                                            let _ = tx2.send(EngEvent::Nav {
                                                tab,
                                                url: u.to_string(),
                                            });
                                        }
                                    }
                                }
                            }
                            "Page.frameStartedLoading" => {
                                let _ = tx2.send(EngEvent::Loading { tab, on: true });
                            }
                            "Page.frameStoppedLoading" => {
                                let _ = tx2.send(EngEvent::Loading { tab, on: false });
                            }
                            "Page.downloadWillBegin" | "Browser.downloadWillBegin" => {
                                let s = |k: &str| {
                                    p.get(k).and_then(|v| v.as_str()).unwrap_or("").to_string()
                                };
                                let guid = s("guid");
                                if !guid.is_empty() {
                                    let _ = tx2.send(EngEvent::DownloadBegin {
                                        tab,
                                        guid,
                                        url: s("url"),
                                        filename: s("suggestedFilename"),
                                    });
                                }
                            }
                            "Page.downloadProgress" | "Browser.downloadProgress" => {
                                let guid = p
                                    .get("guid")
                                    .and_then(|v| v.as_str())
                                    .unwrap_or("")
                                    .to_string();
                                if !guid.is_empty() {
                                    let num = |k: &str| {
                                        p.get(k).and_then(|v| v.as_f64()).unwrap_or(0.0).max(0.0)
                                            as u64
                                    };
                                    let _ = tx2.send(EngEvent::DownloadProgress {
                                        tab,
                                        guid,
                                        total: num("totalBytes"),
                                        received: num("receivedBytes"),
                                        state: p
                                            .get("state")
                                            .and_then(|v| v.as_str())
                                            .unwrap_or("inProgress")
                                            .to_string(),
                                        path: p
                                            .get("filePath")
                                            .and_then(|v| v.as_str())
                                            .unwrap_or("")
                                            .to_string(),
                                    });
                                }
                            }
                            "Page.javascriptDialogOpening" => {
                                let msg = p
                                    .get("message")
                                    .and_then(|x| x.as_str())
                                    .unwrap_or("")
                                    .to_string();
                                let _ = tx2.send(EngEvent::Dialog { tab, text: msg });
                                let _ = tx2.send(EngEvent::Load { tab });
                            }
                            _ => {}
                        }
                    }
                    Err(_) => break,
                }
            }
            open.store(false, Ordering::SeqCst);
            pending2.lock().unwrap().clear();
            let _ = tx.send(EngEvent::Closed { tab });
        });

        Ok(conn)
    }

    fn send(&self, obj: &Value) -> Result<(), String> {
        let data = serde_json::to_vec(obj).map_err(|e| e.to_string())?;
        let mut w = self.writer.lock().map_err(|_| "writer lock")?;
        send_frame(&mut w, 0x1, &data)
    }

    pub fn call(&self, method: &str, params: Value) -> Result<Value, String> {
        self.call_t(method, params, 15000)
    }

    pub fn call_t(&self, method: &str, params: Value, ms: u64) -> Result<Value, String> {
        if !self.open.load(Ordering::SeqCst) {
            return Err("connection closed".into());
        }
        let id = self.next.fetch_add(1, Ordering::SeqCst);
        let (tx, rx) = channel();
        self.pending.lock().unwrap().insert(id, tx);
        let msg = json!({ "id": id, "method": method, "params": params });
        if let Err(e) = self.send(&msg) {
            self.pending.lock().unwrap().remove(&id);
            return Err(e);
        }
        match rx.recv_timeout(Duration::from_millis(ms)) {
            Ok(v) => {
                if let Some(err) = v.get("error") {
                    return Err(err.to_string());
                }
                Ok(v.get("result").cloned().unwrap_or(json!({})))
            }
            Err(_) => {
                self.pending.lock().unwrap().remove(&id);
                Err(format!("timeout {}", method))
            }
        }
    }

    /// Fire-and-forget command (still framed with an id; response ignored).
    pub fn notify(&self, method: &str, params: Value) {
        self.notify_raw(method, params)
    }

    fn notify_raw(&self, method: &str, params: Value) {
        let id = self.next.fetch_add(1, Ordering::SeqCst);
        let msg = json!({ "id": id, "method": method, "params": params });
        let _ = self.send(&msg);
    }

    pub fn is_open(&self) -> bool {
        self.open.load(Ordering::SeqCst)
    }
}

pub const UA_MOBILE: &str = "Mozilla/5.0 (Linux; Android 13; Pixel 7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/158.0.0.0 Mobile Safari/537.36";
pub const UA_DESKTOP: &str = "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/158.0.0.0 Safari/537.36";

const MOBILE_W: i64 = 1080;
const MOBILE_H: i64 = 2100;
/// The page is laid out as a 360 CSS px wide phone viewport and the streamed
/// frame is 360 px wide, so the panel scales it up 3x. Keeping the device
/// scale factor at 1 makes Chromium raster 9x fewer pixels for the same frame.
const MOBILE_CSS_W: i64 = 360;
const MOBILE_CSS_H: i64 = 700;
const DESKTOP_W: i64 = 1280;

/// CSS size of the page viewport for the current mode; touch coordinates from
/// the panel must be mapped into this space.
pub fn viewport_width(desktop: bool) -> i64 {
    if desktop {
        DESKTOP_W
    } else {
        MOBILE_CSS_W
    }
}
pub fn viewport_height(desktop: bool) -> i64 {
    if desktop {
        DESKTOP_W * MOBILE_H / MOBILE_W
    } else {
        MOBILE_CSS_H
    }
}

/// Applies the mobile or desktop web profile: UA string, viewport metrics and
/// touch emulation. Mobile is the default the browser ships with.
pub fn set_mode(conn: &Conn, desktop: bool) {
    let (w, h, mobile, ua) = if desktop {
        (
            DESKTOP_W,
            DESKTOP_W * MOBILE_H / MOBILE_W,
            false,
            UA_DESKTOP,
        )
    } else {
        (MOBILE_CSS_W, MOBILE_CSS_H, true, UA_MOBILE)
    };
    let _ = conn.call(
        "Emulation.setDeviceMetricsOverride",
        json!({ "width": w, "height": h, "deviceScaleFactor": 1, "mobile": mobile }),
    );
    let _ = conn.call("Emulation.setUserAgentOverride", json!({ "userAgent": ua }));
    let _ = conn.call(
        "Emulation.setTouchEmulationEnabled",
        json!({ "enabled": !desktop, "maxTouchPoints": 5 }),
    );
}

/// Best-effort engine bootstrap used by the startup worker.
pub fn boot(
    events: Sender<EngEvent>,
    urls: &[String],
    active: usize,
    desktop: bool,
) -> Result<Vec<TabConn>, String> {
    ensure()?;
    // Targets left over from a previous app run would leak renderers; create
    // the new tabs first, then close the old pages.
    let stale: Vec<String> = list_targets()
        .iter()
        .filter(|t| t.get("type").and_then(|v| v.as_str()) == Some("page"))
        .filter_map(|t| t.get("id").and_then(|v| v.as_str()).map(|s| s.to_string()))
        .collect();
    let mut tabs = Vec::new();
    for (i, u) in urls.iter().enumerate() {
        let id = new_target()?;
        let conn = Conn::connect(100 + i as u64, &id, events.clone())?;
        set_mode(&conn.conn, desktop);
        let _ = conn.conn.call("Page.enable", json!({}));
        if !u.is_empty() && u != "about:blank" {
            let _ = conn.conn.call("Page.navigate", json!({ "url": u }));
        }
        tabs.push(conn);
    }
    if tabs.is_empty() {
        let id = new_target()?;
        let conn = Conn::connect(100, &id, events)?;
        set_mode(&conn.conn, desktop);
        let _ = conn.conn.call("Page.enable", json!({}));
        tabs.push(conn);
    }
    for id in stale {
        close_target(&id);
    }
    let _ = active;
    Ok(tabs)
}

pub fn events() -> (Sender<EngEvent>, Receiver<EngEvent>) {
    channel()
}
