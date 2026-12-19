# Lộ trình trình duyệt Rust cho NovaLinux — `novabrowser`

> **ĐÃ BỊ THAY THẾ (2026-12-19):** người dùng chọn **Fork Gecko/Firefox** → lộ trình mới là `docs/GECKO_BROWSER_ROADMAP.md`. Tài liệu này được giữ làm phương án Rust sạch (không Firefox/Gecko) để tham khảo.


> Tài liệu kiến trúc/lộ trình (chưa phải code). Code từng phase nằm ở
> workspace mới `tools/novabrowser/`; **không** sửa `tools/browser-rs` trong
> lộ trình này.
>
> Trạng thái: đề xuất, 2026-12-19. Đầu ra của lượt thiết kế: bảng 4 phase,
> ma trận phụ thuộc crate, cấu trúc workspace `Cargo.toml`, prompt con cho
> Phase 0, 5 câu hỏi cấu hình cần chốt.

## 0. Bối cảnh & ràng buộc (đọc trước khi làm bất kỳ phase nào)

**Hiện trạng trình duyệt trong repo**

- `tools/browser-rs` (`nova-browser` mặc định): UI Rust trên `nova-ui`
  (DRM/KMS + evdev) nhưng **trang web do Chromium 158 trong
  `/opt/chromeroot` render qua CDP** (`--headless=new --no-sandbox
  --disable-gpu`). `docs/BROWSER_AUDIT.md` ghi rõ Sandbox và GPU
  acceleration **Blocked**. Cấu trúc này **vi phạm ràng buộc mới** (không
  Chromium/Blink/V8), nên `novabrowser` là workspace sạch, tách hoàn toàn.
- `tools/browser` (C, WML/HTML, không JS) là fallback cũ.
- `nova-browser` / `nova-browser` C **giữ nguyên, không xoá, không sửa**
  cho tới khi có quyết định thay thế ở cuối Phase 3 (hoặc muộn hơn).

**Ràng buộc kỹ thuật của thiết bị (violet — Redmi Note 7 Pro, SM6150)**

| Yếu tố | Thực tế trong repo | Hệ quả thiết kế |
|---|---|---|
| CPU/RAM | Snapdragon 675 (8 nhân), 6 GB RAM, không GPU userspace | Mét hiệu năng phải đo thật, ngân sách RSS thấp |
| GPU | `/dev/kgsl-3d0` có, **rootfs OS không có Mesa/DRI/GLES/Vulkan** (`docs/DRIVER_STATUS.md`) | `wgpu` **không chạy được** trên máy hiện tại → CPU raster là mặc định; `novabrowser-gpu` chỉ giữ trait `Surface`, backend `wgpu` để sau |
| Cửa sổ | **Không compositor/WM** — mỗi app tự mở DRM/KMS toàn màn hình 1080×2340 (`docs/ARCHITECTURE.md`) | App sở hữu 1 surface fullscreen; vẽ chrome + nội dung vào framebuffer; tôn trọng safe area + Home Indicator dùng chung (`nova-home-indicator`) |
| Chuyển app | Shell đợi tiến trình foreground; app ghi `/opt/state/after_app` rồi `raise(SIGSTOP)`; Home Indicator vẽ đè bởi `nova-ui` | Không tự tạo Wayland/X11; đăng ký app qua `/opt/apps/<id>/app.conf` + `assets/icon.rgba` (shell quét sẵn) |
| Đóng fd DRM | `browser.md`: tiến trình con phải đóng fd 3..1024 trong `pre_exec` | Bắt buộc cho mọi tiến trình con (tab/media) để shell lấy lại DRM master khi app thoát/crash |
| Build | WSL + `aarch64-linux-gnu-gcc-12`, Rust static (`-C target-feature=+crt-static`, target `aarch64-unknown-linux-gnu`), profile `opt-level="s"`, LTO, `panic="abort"`, `strip` | Dùng đúng khuôn `tools/browser-rs/scripts/build.sh`; host test trên Windows/WSL x86_64, bỏ qua C shim khi target không phải `aarch64` (xem `crates/browser-ui/build.rs`) |
| UI kit C | `tools/ui-kit/{nova-ui,nova-status,nova-kb,nova-clipboard,nova-gesture,nova-home-indicator,nova-scroll,...}.c`; shim `native/vui.c` biên dịch bằng `build.rs`; khi có `NOVA_VQE_UI_ROOT` thì link archive `.vqe` | `novabrowser-ui` sao chép khuôn `build.rs` + shim tối giản, không phụ thuộc crate `browser-ui` |
| Kernel | 4.14 downstream (violet), `kernel/novalinux.config` chỉ là fragment 29 dòng | **Chưa biết** `CONFIG_SECCOMP_FILTER`, `CONFIG_USER_NS`, `*_NS` → Phase 2 phải probe trước khi thiết kế sandbox |
| Đồng hồ | RTC chạy từ 1970 tới khi `time-sync` (NTP) (`docs/HARDWARE_AUDIT.md`) | TLS sẽ fail nếu chưa có giờ đúng → Phase 0 phải phát hiện và báo lỗi rõ (“Đồng hồ chưa đồng bộ”) |
| Mạng | Có `wlan0` + RNDIS; DNS qua `getaddrinfo`; static glibc cần kiểm chứng NSS | Phase 0 phải test phân giải tên miền thật trên máy, có fallback resolver đọc `/etc/resolv.conf` |
| Font | UI shell dùng font nhúng của `nova-ui` (Roboto phủ tiếng Việt); **cấm font dạng pixel**, ưu tiên Google Fonts (OFL) | Font trang web là việc của Phase 3 + `docs/third-party-licenses.md` |

**Ràng buộc sản phẩm (bắt buộc)**

- Viết bằng **Rust**, workspace Cargo đa crate.
- **Không phụ thuộc Chromium/Blink/V8**; **không dùng/fork mã nguồn Firefox/Gecko**.
- Tách bạch tài liệu/kiến trúc với code từng phase; **mỗi phiên chỉ làm một phase**,
  chỉ sang phase sau khi Exit Gate đạt và có báo cáo đo trên máy.
- Không commit/push; không flash `boot`/`recovery` nếu chưa có xác nhận người
  dùng; ghi `CHANGELOG.md` + `CHANGELOG/YYYY-MM-DD.md` + `.workbuddy-ai/memory/`.

**Không mục tiêu (out of scope của lộ trình)**

- Không thay thế shell/`nova-browser` ngay; không DRM/Widevine; không
  WebExtensions; không đồng bộ tài khoản; không Chromium/Gecko dưới mọi hình
  thức (kể cả nhúng engine của họ).

## 1. Bảng tổng quan 4 phase

| Phase | Tên | Mục tiêu chính | Crate/module chạm tới | Exit Gate (tóm tắt) |
|---|---|---|---|---|
| **0** | Shell & Net Stack (MVP khung) | Cửa sổ fullscreen trên NovaLinux; HTTP/1.1 + TLS bằng Rust; hiển thị HTML text + ảnh cơ bản; tab/lịch sử; omnibox | `novabrowser-ui`, `novabrowser-net`, `novabrowser-tab` (parser/layout tối giản), `novabrowser-gpu` (CPU raster), `novabrowser-common` | Build aarch64 static; mở `https://example.com` (TLS xác thực) và fixture local; text tiếng Việt + PNG/JPEG hiển thị; tab mới/đóng/chuyển/khôi phục; lịch sử; back/forward/reload; test host pass; **RSS ≤ 120 MB, mở trang ≤ 3 s**; không đụng `browser-rs` |
| **1** | Embed & Render Core | Đánh giá Servo vs Blitz (timebox), chọn lõi, nhúng vào `novabrowser-tab`, thay renderer tối giản; đo RAM/CPU/thời gian mở trang; làm rõ giới hạn JS/WebGPU | `novabrowser-tab` (trait `Engine`, backend `blitz`/`servo` feature-gated), `novabrowser-gpu` (raster + damage), `novabrowser-ui` (thanh tiến trình, xử lý lỗi engine), `novabrowser-common` | ADR chọn engine có số đo; 5 trang chuẩn đạt ngưỡng; RSS ≤ ngân sách đã chốt; 30 phút soak không crash; wgpu ghi rõ là tắt trên violet |
| **2** | Sandbox & Storage | Tab chạy tiến trình riêng, cô lập (seccomp/namespace nếu kernel cho phép, drop quyền, rlimit); mã hoá cookie/session; tách profile; chặn mixed content/tracker cơ bản | `novabrowser-common` (IPC), `novabrowser-tab` (renderer tiến trình con, không link `net`), `novabrowser-ui` (broker/supervisor, net chỉ ở tiến trình chính), `novabrowser-gpu` (frame qua memfd + fence), `novabrowser-net` (cookie jar mã hoá, blocklist) | `ps` có PID tab riêng; kill tab → browser sống, reload được; tab thử `socket()` bị SIGSYS/chặn; cookie/session trên đĩa là ciphertext; fixture mixed content + tracker bị chặn; giới hạn RAM tab có hiệu lực |
| **3** | Tích hợp sâu NovaLinux OS | Tile/builtin shell + phím tắt/cử chỉ hệ thống, safe area/Home Indicator; download manager; font hệ thống + manifest giấy phép; reader mode; offline mode; media (tùy chọn) | `novabrowser-ui` (shell handoff, downloads, reader, offline, cài đặt), `novabrowser-media` (mới, tùy chọn), `novabrowser-net` (cache offline), `novabrowser-tab` (reader/offline), `native/vui.c`, `tools/shell/shell_core.c` (job_aware/builtin), `build/make_rootfs.sh` | Cài qua rootfs, mở từ tile shell, Home/Recents/đổi app hoạt động; tải file vào thư mục Downloads; trang offline mở khi tắt mạng; `docs/third-party-licenses.md` đủ font/crate; 30 phút soak + báo cáo năng lượng; **có xác nhận mới flash** |

Ghi chú “không gãy”: Phase 0–2 **không** đổi binary mặc định
(`/usr/bin/nova-browser` vẫn là trình duyệt hệ thống). `novabrowser` chỉ chiếm
chỗ khi Phase 3 chốt chuyển giao, và việc flash tách riêng.

## 2. Ma trận phụ thuộc giữa các crate

Quy ước: ✓ phụ thuộc trực tiếp; ○ tùy chọn (feature/tùy phase); ✗ **không bao
giờ** (ràng buộc kiến trúc, có test `cargo tree` kiểm).

| Crate (consumer ↓ / dep →) | common | net | tab | gpu | media | ui-kit C (shim) |
|---|---|---|---|---|---|---|
| `novabrowser-common` | — | – | – | – | – | – |
| `novabrowser-net` | ✓ | — | – | – | – | – |
| `novabrowser-gpu` | ✓ | – | – | — | – | ✓ |
| `novabrowser-tab` | ✓ | **✗** | — | ✓ (raster) | ✗ | – |
| `novabrowser-media` (P3) | ✓ | – | – | ✓ | — | – |
| `novabrowser-ui` (binary `novabrowser`) | ✓ | ✓ | ✓ | ✓ | ○ | ✓ |

**Quy tắc phụ thuộc (áp dụng từ Phase 0, siết ở Phase 2)**

1. `novabrowser-ui` là **composition root** duy nhất tạo cửa sổ, gọi `net` và
   trình bày frame. `novabrowser-net` không phụ thuộc crate nội bộ nào ngoài
   `common` (không kéo UI/gpu vào tầng mạng).
2. `novabrowser-tab` **không bao giờ** link `net`/`rustls`/socket. Phase 0–1
   còn cùng tiến trình nên ranh giới là module/API: tab chỉ nhận byte HTML +
   tài nguyên đã tải và trả `Frame`/`DisplayList`; sang Phase 2 nó thành tiến
   trình riêng và chỉ nói IPC. Gate tự động:
   `cargo tree -p novabrowser-tab | grep -Ei 'rustls|novabrowser-net|reqwest|ureq'` phải rỗng.
3. `novabrowser-gpu` không biết gì về chrome/tab; chỉ có `Surface`/`Canvas`
   (blit RGBA/BGRA, damage rect, fence). Backend `wgpu` **không** nằm trong
   `Cargo.lock` của Phase 0/1 (thêm sau bằng feature và chỉ khi có Vulkan/GLES).
4. `novabrowser-common` là lá: kiểu dữ liệu dùng chung (URL, hình học, lỗi,
   thông điệp IPC phiên bản hoá). Không được kéo crate nặng.
5. Mọi crate phụ thuộc ngoài phải ghi vào `Cargo.lock`, có giấy phép tương
   thích, và được ghi trong `docs/third-party-licenses.md` khi vào rootfs
   (Phase 3) — từ Phase 0 ghi sổ ngay trong `tools/novabrowser/README.md`.

**Sơ đồ tiến trình theo phase**

```
Phase 0–1 (1 tiến trình):              Phase 2+ (đa tiến trình):

  novabrowser (ui)                       novabrowser (ui)  ── net (rustls) ── Internet
   ├─ chrome/tabs/omnibox                 ├─ chrome/tabs/omnibox, broker IPC, storage mã hoá
   ├─ net (fetch, TLS, cookie)            ├─ gpu present (DRM/KMS)
   ├─ tab (parse/layout/frame)            └─ gpu ◄─ memfd frame ─┐
   └─ gpu present (CPU → DRM)                    │ IPC socketpair │
                                                 ▼                 │
                                          novabrowser-tab (seccomp, rlimit,
                                          không socket, drop quyền) ─┘
                                          novabrowser-media (P3, tùy chọn)
```

## 3. Cấu trúc thư mục & `Cargo.toml` (workspace `novabrowser`)

```
tools/novabrowser/
├── Cargo.toml                      # workspace
├── Cargo.lock                      # commit khi có (khoá phiên bản, offline build)
├── .cargo/config.toml              # linker + crt-static cho aarch64
├── rust-toolchain.toml             # ghim bản rustc dùng chung với browser-rs
├── README.md                       # cách build/test/deploy + sổ giấy phép crate
├── native/
│   └── vui.c                       # shim C tối giản trên nova-ui (chép khuôn từ browser-rs)
├── crates/
│   ├── novabrowser-common/
│   │   ├── Cargo.toml
│   │   └── src/{lib.rs, url.rs, geometry.rs, error.rs, ipc.rs}
│   ├── novabrowser-net/
│   │   ├── Cargo.toml
│   │   └── src/{lib.rs, http1.rs, tls.rs, dns.rs, cookie.rs, cache.rs}
│   ├── novabrowser-gpu/
│   │   ├── Cargo.toml
│   │   └── src/{lib.rs, surface.rs, cpu.rs, damage.rs}
│   ├── novabrowser-tab/
│   │   ├── Cargo.toml
│   │   └── src/{lib.rs, html.rs, dom.rs, layout.rs, image.rs, frame.rs}
│   │        # Phase 1 thêm engine.rs + engine/{blitz.rs | servo.rs} (feature-gated)
│   └── novabrowser-ui/
│       ├── Cargo.toml
│       ├── build.rs                # biên dịch native/vui.c + ui-kit (như browser-ui)
│       └── src/{main.rs, app.rs, chrome.rs, input.rs, store.rs, debug.rs,
│                views/{browser.rs, tabs.rs, history.rs}}
│       # Phase 3: novabrowser-media (crate mới) + views/{downloads.rs, reader.rs}
├── fixtures/
│   ├── basic.html                  # tiêu đề, h1, p tiếng Việt có dấu, danh sách, ảnh
│   ├── image.png / image.jpg       # ảnh nhỏ + ảnh lớn để test giới hạn
│   ├── slow.html / big.html        # test stop/timeout/giới hạn kích thước
│   └── tls/                        # chứng chỉ self-signed cho test chấp nhận/từ chối
└── scripts/
    ├── build.sh                    # cargo build --release --target aarch64-unknown-linux-gnu
    ├── host-test.sh                # cargo test trên host (bỏ shim C)
    └── deploy.sh                   # đẩy binary + app.conf lên máy qua tools/ssh-exec.py
```

Tên binary: **`novabrowser`** (không đè `/usr/bin/nova-browser`). Gói app để
shell nhận: `/opt/apps/novabrowser/app.conf` (`NAME=...`, `EXEC=/usr/bin/novabrowser`)
+ `assets/icon.rgba`; lúc test có thể để binary ở `/usr/bin/novabrowser` hoặc
`/opt/apps/novabrowser/` tùy shell quét.

### `tools/novabrowser/Cargo.toml`

```toml
[workspace]
members = [
    "crates/novabrowser-common",
    "crates/novabrowser-net",
    "crates/novabrowser-gpu",
    "crates/novabrowser-tab",
    "crates/novabrowser-ui",
    # Phase 3 (tùy chọn): "crates/novabrowser-media",
]
resolver = "2"

[workspace.package]
version = "0.1.0"
edition = "2021"
license = "MIT OR Apache-2.0"   # chốt lại theo giấy phép repo nếu khác
rust-version = "1.80"

[workspace.dependencies]
serde = { version = "1", features = ["derive"] }
serde_json = "1"

[profile.release]
opt-level = "s"
lto = true
codegen-units = 1
panic = "abort"
strip = true
```

Ghi chú: `panic="abort"` giống `browser-rs`; ở Phase 2 tiến trình tab chết là
bình thường (UI báo “Trang bị lỗi” + thử lại), không được để panic của tab
kéo UI chết theo — đó là lý do tách tiến trình.

### `.cargo/config.toml` (chép khuôn `tools/browser-rs/.cargo/config.toml`)

```toml
[target.aarch64-unknown-linux-gnu]
linker = "aarch64-linux-gnu-gcc-12"
rustflags = ["-C", "target-feature=+crt-static"]
```

### `Cargo.toml` từng crate (Phase 0 — tối giản, có lý do từng crate)

```toml
# crates/novabrowser-common/Cargo.toml
[package]
name = "novabrowser-common"
version.workspace = true
edition.workspace = true
license.workspace = true

[dependencies]
serde = { workspace = true }          # IPC/store kiểu dữ liệu
serde_json = { workspace = true }     # store JSON + IPC v0 (đổi sang nhị phân ở P2 nếu cần)

# crates/novabrowser-net/Cargo.toml
[package]
name = "novabrowser-net"
version.workspace = true
edition.workspace = true
license.workspace = true

[dependencies]
novabrowser-common = { path = "../novabrowser-common" }
rustls = { version = "0.23", default-features = false, features = ["ring", "std", "tls12"] }
rustls-pki-types = "1"
webpki-roots = "0.26"                  # CA bundle (MPL-2.0 theo dõi giấy phép)
ring = "0.17"                          # crypto provider, cross cần CC_aarch64_unknown_linux_gnu
[features]
default = []
gzip = ["dep:flate2"]                  # để sau Phase 0: nén nội dung
```

- DNS Phase 0: dùng `std::net::ToSocketAddrs` (libc `getaddrinfo`); nếu static
  glibc trên máy không phân giải được (NSS), thêm resolver đọc
  `/etc/resolv.conf` + UDP/53 thuần Rust (không kéo tokio).
- HTTP/2 (`h2`) và HTTP/3/QUIC chỉ thêm khi có nhu cầu thực tế ở Phase 1/3;
  Phase 0 chỉ HTTP/1.1 + TLS (GET, chunked, redirect, header, timeout).
- Không dùng `reqwest`/`hyper`/`tokio` ở Phase 0 để kiểm soát kích thước và
  cross-build; nếu sau này cần, ghi sổ giấy phép + đo RSS.

```toml
# crates/novabrowser-gpu/Cargo.toml
[package]
name = "novabrowser-gpu"
version.workspace = true
edition.workspace = true
license.workspace = true

[dependencies]
novabrowser-common = { path = "../novabrowser-common" }
# Phase 0: CPU raster tự viết (RGBA8888 + blit + damage rect), không phụ thuộc ngoài.
# KHÔNG thêm wgpu ở Phase 0/1: violet không có Vulkan/GLES trong rootfs.
[features]
default = ["cpu"]
cpu = []
# wgpu = ["dep:wgpu"]   # chỉ bật khi có driver Vulkan/GLES thật (Phase 3+, quyết định riêng)

# crates/novabrowser-tab/Cargo.toml
[package]
name = "novabrowser-tab"
version.workspace = true
edition.workspace = true
license.workspace = true

[dependencies]
novabrowser-common = { path = "../novabrowser-common" }
novabrowser-gpu = { path = "../novabrowser-gpu" }
html5gum = "0.5"        # tokenizer HTML5 (MIT) — Phase 0 chỉ cần tokenize + cây tối giản
png = "0.17"            # decode PNG
zune-jpeg = "0.4"       # decode JPEG
# KHÔNG BAO GIỜ thêm novabrowser-net / rustls / socket ở đây.

# crates/novabrowser-ui/Cargo.toml
[package]
name = "novabrowser-ui"
version.workspace = true
edition.workspace = true
license.workspace = true

[[bin]]
name = "novabrowser"
path = "src/main.rs"

[dependencies]
novabrowser-common = { path = "../novabrowser-common" }
novabrowser-net = { path = "../novabrowser-net" }
novabrowser-tab = { path = "../novabrowser-tab" }
novabrowser-gpu = { path = "../novabrowser-gpu" }
serde = { workspace = true }
serde_json = { workspace = true }

[build-dependencies]
# Không cần crate `cc`: build.rs gọi trực tiếp gcc như browser-ui (xem khuôn).
```

`novabrowser-ui/build.rs` chép khuôn `tools/browser-rs/crates/browser-ui/build.rs`:
target bắt đầu bằng `aarch64` mới biên dịch `native/vui.c` + các file
`tools/ui-kit/*.c` cần thiết (`nova-ui.c`, `nova-gesture.c`,
`nova-home-indicator.c`, `nova-scroll.c`, `nova-status.c`, `nova-kb.c`,
`nova-clipboard.c`) bằng `aarch64-linux-gnu-gcc-12`, ưu tiên archive trong
`NOVA_VQE_UI_ROOT` nếu có; host test bỏ qua shim hoàn toàn.

## 4. Chi tiết từng phase

### Phase 0 — Shell & Net Stack (MVP khung)

**Mục tiêu**

- Dựng workspace `tools/novabrowser` sạch, build ra `novabrowser` aarch64
  static, chạy fullscreen trên violet (DRM/KMS qua shim `nova-ui`).
- `novabrowser-net`: HTTP/1.1 + TLS (`rustls`, xác thực chứng chỉ, **không có
  cờ bỏ qua**), redirect, chunked, timeout, giới hạn kích thước, cookie jar cơ
  bản, cache trong RAM (không cần đĩa), DNS hệ thống.
- `novabrowser-tab`: parser HTML tối giản (title, h1–h3, p, br, hr, ul/ol/li,
  strong/em, a, img; bỏ qua script/style), layout một cột theo chiều rộng
  viewport, decode PNG/JPEG, vẽ chữ tiếng Việt (dùng `nv_text` của shim hoặc
  rasterizer của gpu crate — chốt trong prompt Phase 0), cuộn dọc.
- `novabrowser-gpu`: `Canvas` RGBA + blit lên framebuffer `nova-ui`, damage
  rect, ghép frame; chỉ CPU.
- `novabrowser-ui`: khung cửa sổ (status bar + toolbar dưới kiểu app Nova:
  Back/Forward, omnibox, tab counter, menu), màn New Tab đơn giản, omnibox
  nhập URL/tìm kiếm cơ bản, bàn phím ảo (dùng `nova-kb` hoặc QWERTY tối giản
  — chưa cần Telex), tab mới/đóng/chuyển/khôi phục phiên, lịch sử (xem/xoá/mở),
  thanh tiến trình + nút Dừng, xử lý lỗi rõ ràng (mất mạng, TLS, đồng hồ sai).
- Ghi trạng thái debug `novabrowser` (theo khuôn `/opt/state/debug/appcmd` của
  `nova-ai`/`nova-browser`): `state url title tabs active loading err rss_kb`.

**Crate/module chạm tới**

`novabrowser-common` (`url`, `geometry`, `error`, `ipc` placeholder),
`novabrowser-net` (`dns`, `tls`, `http1`, `cookie`, `cache`), `novabrowser-tab`
(`html`, `dom`, `layout`, `image`, `frame`), `novabrowser-gpu` (`canvas`,
`surface`), `novabrowser-ui` (`main`, `app`, `chrome`, `input`, `store`,
`debug`, `views/*`), `native/vui.c`, `scripts/{build,host-test,deploy}.sh`,
`fixtures/*`.

**Việc KHÔNG làm ở Phase 0** (để chống gãy)

Không Servo/Blitz, không JS engine, không sandbox/đa tiến trình, không HTTP/2,
HTTP/3, không `wgpu`, không đổi `tools/browser-rs`, không sửa shell, không
thêm vào `make_rootfs.sh`, không flash, không bookmarks/reader/offline/media.

**Rủi ro dễ gãy & cách chống**

| Rủi ro | Dấu hiệu | Cách chống |
|---|---|---|
| Cross-build `ring`/`rustls` cho aarch64 | `ring` lỗi `cc`/asm khi `cargo build --target aarch64` | Đặt `CC_aarch64_unknown_linux_gnu=aarch64-linux-gnu-gcc-12`, `AR_aarch64_unknown_linux_gnu=aarch64-linux-gnu-ar`; build trong WSL (không dùng rustc Windows cho target Linux); kiểm `file` = ELF aarch64 static-pie |
| DRM master / shell tranh cửa sổ | `drm: ... master` lỗi hoặc frame đen khi chạy từ SSH lúc shell đang giữ DRM | Chỉ mở thiết bị sau khi được shell launch (qua app tile `/opt/apps/novabrowser`) hoặc quy trình tạm dừng shell đã ghi trong `docs/browser.md`; khi launch con phải đóng fd 3..1024 |
| DNS trên static glibc | `ToSocketAddrs` fail dù `ping`/`wget` được | Test ngay từ Phase 0 trên máy; fallback đọc `/etc/resolv.conf` + UDP/53; ghi bằng chứng vào báo cáo |
| Đồng hồ RTC 1970 → TLS fail | `certificate not valid yet`/`expired` | Phát hiện `SystemTime` < 2024 → báo “Đồng hồ chưa đồng bộ, hãy kết nối mạng để cập nhật giờ” + nút thử lại; không bỏ qua xác thực chứng chỉ |
| TLS/bundle chứng chỉ quá lớn hoặc thiếu | RSS/binary phình, thiếu CA | Dùng `webpki-roots`; đo kích thước; test với `example.com`, `wikipedia.org`, và cert tự ký trong `fixtures/tls` phải **bị từ chối** |
| `img` kích thước lớn/ảnh bomb | treo UI/OOM | Giới hạn ≤ 4096×4096 px, 8 MB/ảnh, 5 ảnh song song tối đa; decode trong luồng riêng nếu > 1 MB; bỏ ảnh lỗi và hiển thị placeholder |
| HTML lỗi làm panic parser | app chết trắng | Parser không panic trên input mọi byte; test fuzz nhẹ (100 file fixtures/ngẫu nhiên); `catch_unwind` ở tầng xử lý trang (nếu profile unwind) hoặc trả lỗi có kiểm soát |
| Text tiếng Việt vỡ dấu/thiếu glyph | chữ “ệ” thành ô vuông | Dùng đúng font `nv_text` (Roboto phủ 70/70 ký tự) hoặc font nhúng OFL; test fixture có “Tiếng Việt, ệ, ữ, ợ”; **không dùng font pixel** |
| Bàn phím ảo chặn nội dung | omnibox không gõ được/nuốt touch | Tái dùng cơ chế bàn phím của `browser-rs`/`nova-kb`; ưu tiên QWERTY + số; test `type`/`send`/`tap` qua debug |
| Khôi phục phiên/tabs ghi đè dữ liệu | session rỗng sau crash | Ghi atomic `tmp` + `rename`, chịu lỗi đọc = bỏ qua; lưu dưới `/opt/state/novabrowser/` |
| Phụ thuộc ngoài kéo Chromium/V8 | `Cargo.lock` có crate cấm | Gate kiểm `cargo tree` + `Cargo.lock`; chỉ dùng crate đã duyệt |
| Kích thước binary/RSS vượt ngân sách | RSS > 120 MB | `opt-level="s"`, LTO, `strip`, không tokio; đo `/proc/<pid>/status` VmRSS trong báo cáo |

**Tiêu chí nghiệm thu (Exit Gate) — phải có bằng chứng đo**

1. **Build**: `scripts/build.sh` trong WSL tạo `novabrowser` tĩnh aarch64;
   `file` = `ELF 64-bit ... statically linked`; ghi sha256 + kích thước vào
   báo cáo. Host test: `cargo test --workspace` (bỏ `novabrowser-ui` shim
   nếu cần) pass 100%.
2. **Ràng buộc sạch**: `cargo tree` không có `chromium`, `v8`, `gecko`,
   `servo`, `spider`; `novabrowser-tab` không kéo `rustls`/`net`.
3. **Cửa sổ**: mở được fullscreen 1080×2340 trên máy (chạm tile app trong
   shell hoặc quy trình đã ghi), chrome + nội dung vẽ đúng; thoát (phím 116
   hoặc menu) trả lại shell bình thường; không làm shell mất DRM.
4. **Mạng + TLS**: `https://example.com` hiển thị đúng tiêu đề + đoạn chữ
   (TLS xác thực với giờ đúng); `http://example.com` redirect sang HTTPS;
   server local tự ký **bị từ chối** với thông báo lỗi; trang `slow.html`
   dừng được bằng nút Dừng; quá 15 s báo timeout.
5. **Render**: fixture `basic.html` hiển thị title, h1, p tiếng Việt có dấu,
   danh sách, ảnh PNG + JPEG (1 ảnh remote); cuộn dọc bằng cử chỉ chạm tới
   cuối trang (so hash vùng nội dung trước/sau); ảnh > giới hạn bị thay
   placeholder không crash.
6. **Tab & lịch sử**: mở tab mới, chuyển tab, đóng tab; mở lại app khôi phục
   đúng số tab + URL; lịch sử ghi URL/title/thời gian, mở lại từ lịch sử, xoá
   từng mục; Back/Forward/Reload đúng; debug state phản ánh `tabs active url title`.
7. **Hiệu năng (đo trên máy, ghi báo cáo)**: mở `example.com` từ lúc chạm đến
   frame đầu tiên ≤ 3,0 s; RSS sau khi tải ≤ 120 MB (đọc `VmRSS`); CPU rảnh sau
   khi tải ≤ 2% (đo 5 s); cuộn trang không giật > 100 ms/frame trung bình.
8. **Tài liệu**: `docs/novabrowser-phase0-report.md` (số đo, ảnh PPM chụp
   màn hình, lỗi đã gặp + cách xử lý, giới hạn còn lại); cập nhật `CHANGELOG.md`,
   `CHANGELOG/YYYY-MM-DD.md`, `.workbuddy-ai/memory/`; `docs/README.md` thêm
   mục link.
9. **Không phá hiện trạng**: `git status` cho thấy không sửa `tools/browser-rs`,
   không sửa `tools/shell*`, không flash gì; `/usr/bin/nova-browser` trên máy
   vẫn hoạt động như cũ.

### Phase 1 — Embed & Render Core

**Mục tiêu**

- Chọn lõi render bằng **spike có giới hạn thời gian** (đề xuất: 1 phiên
  build thử + 1 phiên đo): **Servo** (duyệt web thật, JS qua SpiderMonkey,
  nặng, cross-compile khó) vs **Blitz** (HTML/CSS nhẹ thuần Rust, dùng
  Stylo/markup5ever, JS tùy chọn Boa, không Web API đầy đủ, WebGPU không có
  trên violet).
- Nhúng lõi được chọn vào `novabrowser-tab` sau trait `Engine`
  (`load(html, base_url) -> DisplayList/Frame`, `resize(w)`, `scroll(y)`,
  `hit_test(x,y)`), giữ nguyên giao diện với `novabrowser-ui`; thay renderer
  tối giản của Phase 0 (giữ lại làm fallback feature `minimal` khi engine
  lỗi/không build được).
- Làm rõ giới hạn JS/WebGPU trong tài liệu và trên UI (banner “Trang này cần
  JavaScript” khi engine không chạy được script).

**Crate/module chạm tới**

`novabrowser-tab` (`engine.rs`, `engine/blitz.rs`, `engine/servo.rs` sau
feature), `novabrowser-gpu` (raster + damage, đo thời gian raster), 
`novabrowser-ui` (hiển thị tiến trình/tải, lỗi engine, banner giới hạn),
`novabrowser-common` (metric struct), `docs/novabrowser-engine-decision.md`
(ADR), `fixtures/pages/*` (5 trang chuẩn + ảnh tham chiếu).

**Rủi ro dễ gãy**

| Rủi ro | Chi tiết | Cách chống |
|---|---|---|
| Servo không cross-build được cho aarch64 glibc static | cần clang/llvm, fontconfig/freetype/harfbuzz/icu, mozjs/SpiderMonkey; thời gian build lớn; bản `servo` chưa ổn định API | Timebox: nếu không build hoặc không chạy được trên máy trong 1 phiên → loại, ghi lý do + log vào ADR; ưu tiên Blitz |
| Blitz thiếu tính năng/không ổn định | pre-1.0, CSS/JS hạn chế, API đổi | Ghim version chính xác trong `Cargo.lock`, bọc sau trait `Engine`, giữ fallback `minimal`; ghi rõ trang nào không render được |
| SpiderMonkey vi phạm tinh thần “không Firefox/Gecko” | là mã Mozilla (MPL-2.0), khác Gecko nhưng cùng tổ chức | Phải có câu trả lời của người dùng ở câu hỏi cấu hình Q3 trước khi bật Servo/SpiderMonkey; nếu không đồng ý → Blitz + Boa hoặc không JS |
| Font tiếng Việt + font trang web | Servo/Blitz cần font backend (fontconfig/freetype) | Phase 1 chỉ dùng font hệ thống/bundled OFL Roboto; kiểm tra “ệ, ữ, ợ”; không font pixel |
| RAM vượt ngân sách | engine + DOM + paint có thể 200–500 MB | Đo RSS trên máy trước/sau; đặt ngân sách chốt từ Q1; nếu vượt → giảm trang/không JS |
| Thời gian mở trang chậm | parse + layout + raster CPU 1080×2340 | Đo từng chặng (fetch/parse/layout/raster/present); tối ưu damage rect, chỉ raster vùng nhìn thấy |
| wgpu tưởng dùng được | rootfs không có Vulkan/GLES; kgsl không tương thích Mesa (`DRIVER_PORTING_GUIDE.md`) | **Không** thêm wgpu vào build máy; ghi rõ “CPU raster” trong báo cáo; wgpu chỉ thử trên host/future |
| Giấy phép engine/crate | MPL-2.0 (Servo/SpiderMonkey, webpki-roots), MIT/Apache (Blitz/Boa) | Ghi vào `docs/third-party-licenses.md` ngay từ Phase 1 |

**Tiêu chí nghiệm thu (Exit Gate)**

1. **ADR có số**: bảng so sánh Servo vs Blitz (build được? thời gian build,
   kích thước binary, RSS trang trống, render 5 trang, JS có/không, giấy phép,
   rủi ro cross-compile) + quyết định ký tên ngày; ít nhất thử build **cả
   hai** (nếu một cái thất bại, có log lỗi cụ thể).
2. **Tích hợp**: `novabrowser --engine=<chosen>` (mặc định engine chọn) render
   được 5 trang fixture/chuẩn (example.com, wikipedia mobile, trang nhiều ảnh,
   trang tiếng Việt, trang có JS đơn giản) trên máy; ít nhất 3/5 trang đúng
   nội dung so ảnh tham chiếu (so pixel/hash vùng nội dung hoặc đọc text DOM).
3. **Hiệu năng đo trên máy**: báo cáo bảng thời gian mở trang (fetch/parse/
   layout/raster/present), RSS đỉnh, CPU 5 s sau tải, thời gian cuộn 1 màn;
   RSS đỉnh ≤ ngân sách đã chốt ở Q1 (mặc định đề xuất ≤ 300 MB với Blitz /
   ≤ 450 MB nếu Servo được duyệt) hoặc có quyết định hạ cấp tính năng kèm số.
4. **JS/WebGPU**: tài liệu + banner UI nói rõ trang nào cần JS, engine có
   chạy JS không (Boa/SpiderMonkey/không); xác nhận không dùng V8/Blink;
   WebGPU ghi “không hỗ trợ trên violet”.
5. **Ổn định**: 30 phút soak (tự động mở/đóng/đổi tab 5 trang) không crash,
   RSS không tăng vô hạn (ghi RSS đầu/cuối).
6. **Fallback**: cờ `--engine=minimal` vẫn render như Phase 0; test host pass;
   cập nhật báo cáo + CHANGELOG + memory.

### Phase 2 — Sandbox & Storage

**Mục tiêu**

- Tách **tiến trình tab** thật: `novabrowser` (UI + net + storage + trình bày)
  spawn `novabrowser-tab` cho mỗi tab (hoặc mỗi site-instance) qua
  `socketpair`/pipe IPC; tab không có socket mạng, chỉ nhận yêu cầu tài
  nguyên từ broker và trả frame/display list.
- Probe kernel 4.14 trên máy trước: `/proc/config.gz` (nếu có),
  `/proc/self/status` (`Seccomp`), thử `unshare(CLONE_NEWUSER|NEWPID|NEWNS|NEWNET)`,
  `prctl(PR_SET_SECCOMP)`; ghi kết quả vào `docs/novabrowser-sandbox-probe.md`.
- Áp tối đa những gì kernel cho phép, theo thứ tự ưu tiên:
  1. Tiến trình riêng + đóng fd thừa + rlimit (`RLIMIT_AS`, `RLIMIT_NOFILE`,
     `RLIMIT_CPU`) + `PR_SET_NO_NEW_PRIVS`.
  2. Seccomp-bpf whitelist syscall tối thiểu cho renderer (cấm `socket`,
     `connect`, `bind`, `listen`, `execve`, `ptrace`, `ioctl` nguy hiểm…);
     syscall lạ → `SIGSYS` (log lại).
  3. Drop quyền (nếu đang root): chuyển sang uid/gid không đặc quyền
     (ví dụ `nobody`) trước khi vào vòng render.
  4. Namespace (PID/mount/net IPC) **nếu** `CONFIG_*_NS` bật; dùng
     `pivot_root`/chroot tối thiểu chỉ khi có mount namespace; không có thì
     ghi rõ giới hạn.
- IPC: thông điệp phiên bản hoá trong `novabrowser-common::ipc` (enum
  `UiToTab`/`TabToUi`, giới hạn kích thước, timeout); frame từ tab sang UI qua
  **memfd** (`memfd_create` nếu kernel hỗ trợ, fallback tmpfs `/dev/shm` hoặc
  pipe nếu không) + fence (eventfd/pipe) để UI biết frame sẵn sàng.
- Storage: cookie jar + session + localStorage (từ Phase 1/2) **mã hoá khi
  nghỉ** (ChaCha20-Poly1305, khoá ngẫu nhiên 32 byte mỗi profile, file mode
  0600 dưới `/opt/state/novabrowser/profiles/<id>/`); tách profile thường /
  ẩn danh (in-memory) / profile đặt tên; xoá dữ liệu theo site.
- Chính sách: chặn **mixed content chủ động** (script/iframe/fetch/ws http
  trong trang https), chặn tracker cơ bản bằng danh sách hosts đóng gói kèm
  (ghi nguồn + giấy phép), cảnh báo trang không an toàn; không có nút bỏ qua
  lỗi chứng chỉ.

**Crate/module chạm tới**

`novabrowser-common` (`ipc.rs` mở rộng, `sandbox.rs` hằng số policy),
`novabrowser-tab` (`main.rs` cho binary `novabrowser-tab`, `renderer.rs`,
`raster_worker.rs`; **không** kéo net), `novabrowser-ui` (`supervisor.rs`,
`broker.rs`, `ipc_client.rs`, `store/{profile,cookie_store,session}.rs`),
`novabrowser-net` (`cookie.rs` mã hoá, `blocklist.rs`, `policy.rs`),
`novabrowser-gpu` (`shm_frame.rs`, `fence.rs`), `scripts/host-test.sh`
(test IPC/sandbox), `scripts/sandbox-probe.sh` (chạy trên máy).

**Rủi ro dễ gãy**

| Rủi ro | Chi tiết | Cách chống |
|---|---|---|
| Kernel không bật `USER_NS`/`*_NS` | Android kernel 4.14 thường tắt userns; chưa có config đầy đủ trong repo | Probe trước; không hứa namespace trong gate; bắt buộc seccomp filter (nếu có `CONFIG_SECCOMP_FILTER`) + drop uid + rlimit; ghi rõ “cô lập mức X” |
| Seccomp không bật được | `PR_SET_SECCOMP` trả `EINVAL`/`EPERM` | Probe bằng chương trình nhỏ; nếu không có seccomp filter → dùng drop uid + rlimit + không truyền fd mạng + kiểm tra trạng thái tiến trình; ghi rõ nợ kỹ thuật |
| App chạy root | Toàn bộ OS là root → drop uid có thể làm hỏng truy cập `/opt` (quyền dir) | Chuyển dữ liệu cần thiết qua IPC trước khi drop; tab chỉ đọc memfd/pipe; test kỹ; nếu drop uid làm hỏng shm/DRM (tab không cần DRM) → giữ uid thấp bằng `setresuid` sau khi mở IPC |
| Frame IPC treo/lệch | UI chờ frame mãi, tab chết giữa chừng | Timeout + supervisor `waitpid`; tab chết → UI hiện “Trang bị lỗi” + Tải lại; không giữ shm của tab đã chết |
| Rò fd DRM/thiết bị sang tab | Shell mất DRM master khi app thoát; tab mở được `/dev/dri` | `pre_exec`: đóng fd 3..1024 (trừ đúng fd IPC cần), `close_range` nếu kernel hỗ trợ; tab không mở `/dev/*`; kiểm `ls -l /proc/<tab>/fd` trong bằng chứng |
| Mã hoá khoá lưu sai chỗ | Khoá nằm cạnh ciphertext ai đọc cũng được | File khoá 0600 trong thư mục profile 0700; ghi rõ đây là bảo vệ dữ liệu khi nghỉ, không chống root đọc trực tiếp; không log khoá/cookie |
| Mixed content/tracker chặn nhầm | Trang hợp lệ trắng trơn | Có màn “Đã chặn N mục”, test fixture 2 chiều (chặn + không chặn nhầm), danh sách tracker nhỏ + cho phép tắt |
| Cookie jar hiện có phình dữ liệu | file tăng vô hạn | Giới hạn số cookie/site + hạn/thu hồi, ghi atomic, xoá khi hết hạn |
| Tăng binary/kích thước do crypto crate | `chacha20poly1305` + ring đã có từ net | Dùng lại `ring` (đã có) nếu đủ, hoặc RustCrypto nhỏ; đo lại kích thước |

**Tiêu chí nghiệm thu (Exit Gate)**

1. **Probe có bằng chứng**: `docs/novabrowser-sandbox-probe.md` ghi kết quả
   từng cơ chế trên máy (seccomp filter, userns, pid/mount/net ns, memfd,
   `no_new_privs`, rlimit) kèm lệnh + output.
2. **Đa tiến trình**: mở 2 tab → `ps` thấy 2 tiến trình `novabrowser-tab`
   (PID khác UI); kill một tab (`kill -9 <pid>`) → UI sống, tab đó hiện
   “Trang bị lỗi”, bấm Tải lại tạo tab mới hoạt động; đóng tab thu hồi tiến
   trình (không zombie).
3. **Cô lập**: tiến trình tab thử `socket(AF_INET)` (bằng test helper build
   kèm hoặc `strace`) → bị chặn (`SIGSYS`/`EPERM`), log supervisor; tab không
   có fd `/dev/dri`, `/dev/snd`, `/proc/1/…` ngoài phạm vi cho phép; rlimit
   `RLIMIT_AS` có hiệu lực (thử trang/script nhớ lớn bị giới hạn).
4. **IPC/frame**: frame qua memfd/shm hoạt động, không copy toàn màn hình
   qua socket; đo kích thước/thời gian frame; UI vẫn cuộn mượt tối thiểu như
   Phase 1 (ghi số).
5. **Mã hoá**: file cookie/session trên `/opt/state/novabrowser/profiles/...`
   không chứa domain/cookie dạng rõ (`strings`/`grep` không thấy); mở lại app
   khôi phục đúng; tách profile thường/ẩn danh (ẩn danh xoá khi đóng).
6. **Chính sách**: fixture https nhúng `<img src="http://...">` và
   `<script src="http://...">` → chủ động bị chặn + có đếm “Đã chặn”; fixture
   chứa domain tracker trong danh sách → bị chặn; không chặn nhầm trang chuẩn.
7. **Hồi quy**: toàn bộ gate Phase 0/1 vẫn pass (chạy lại bộ kiểm tra);
   `cargo tree -p novabrowser-tab` không có net/rustls; test host pass; báo
   cáo + CHANGELOG + memory.

### Phase 3 — Tích hợp sâu NovaLinux OS

**Mục tiêu**

- Đăng ký `novabrowser` thành app hệ thống: tile + builtin trong shell;
  `job_aware("/usr/bin/novabrowser")` + `NOVA_SHELL_JOB` để Home/Recents/cử
  chỉ ngang hoạt động như `nova-browser`; safe area + Home Indicator dùng
  chung (`nova-home-indicator`, `nv_hi_*`); bàn phím OS `nova-kb` cho form/
  omnibox; clipboard; debug channel chuẩn.
- Download manager: hàng đợi, tiến trình, tạm dừng/tiếp tục/hoàn tất/lỗi,
  thư mục tải `/opt/state/Downloads` (hoặc thống nhất với `browser-download`),
  mở file bằng app hệ thống, xoá; kiểm tra dung lượng trống.
- Font hệ thống: nạp font trong `/usr/share/fonts` + font OFL đóng gói sẵn
  (ưu tiên Google Fonts, **không font pixel**); `docs/third-party-licenses.md`
  ghi nguồn + giấy phép từng font/crate; font fallback phủ tiếng Việt.
- Reader mode: trích nội dung chính (bỏ nav/quảng cáo/script), typography
  đọc (cỡ chữ, nền tối/sáng, lưu trữ cục bộ), vào/thoát từ menu.
- Offline mode: lưu trang (HTML + ảnh + CSS + font cần thiết) thành gói
  offline dưới `/opt/state/novabrowser/offline/<id>/`; mở lại không cần mạng
  từ Lịch sử/Offline; xoá; cache HTTP đĩa có giới hạn dung lượng + LRU.
- Media (tùy chọn, chốt theo Q5): `novabrowser-media` tiến trình riêng decode
  phần mềm giới hạn (audio WAV/MP3/Opus/Vorbis; ảnh GIF/WebP; video sau),
  hoặc bấm video mở app phát hiện có (mặc định đề xuất).
- Chuyển giao: quyết định có đặt `novabrowser` làm mặc định thay
  `nova-browser` hay không (tách quyết định, cần xác nhận người dùng); build
  rootfs/boot/recovery + flash chỉ khi có xác nhận.

**Crate/module chạm tới**

`novabrowser-ui` (`views/downloads.rs`, `views/reader.rs`, `views/offline.rs`,
`shell.rs` handoff, `store/offline.rs`, `store/cache_disk.rs`),
`novabrowser-net` (`cache_disk.rs`, `download.rs`), `novabrowser-tab`
(`reader.rs`, `offline.rs`), `novabrowser-media` (crate mới nếu chọn B),
`native/vui.c`, `tools/shell/shell_core.c` (`job_aware`, builtin `novabrowser`),
`tools/shell/shell_icons.c` (icon), `build/make_rootfs.sh`,
`tools/ui-kit/nova-home-indicator.*` (dùng, không sửa nếu không cần),
`docs/third-party-licenses.md`, `tools/nova-browser`? (không).

**Rủi ro dễ gãy**

| Rủi ro | Chi tiết | Cách chống |
|---|---|---|
| Sửa shell làm hỏng launch app khác | `job_aware` ảnh hưởng vòng wait/foreground, ZCode agent cũng sửa shell | Thay đổi tối thiểu, giữ nguyên hành vi đường cũ; build `nova-shell` bằng zig có kiểm tra; test mở/đóng từng app khác sau khi sửa; nếu rủi ro cao → để app tự thoát khi nhận cử chỉ Home (không job-aware) ở v1 |
| Handoff DRM khi đổi app | app không nhả DRM, shell không lấy lại master | Tái dùng đúng quy trình `after_app` + `SIGSTOP` của `browser-rs` (đã kiểm chứng); đóng fd 3..1024 cho tiến trình con; test Home/Recents/prev/next |
| Font trang web không dấu tiếng Việt | thiếu font fallback | Dùng Roboto/Noto OFL phủ tiếng Việt; test “ệ, ữ, ợ”; ghi giấy phép; không dùng pixel font |
| Download ghi tràn bộ nhớ | đĩa đầy | Kiểm `statvfs` trước/cập nhật; ghi `.part` rồi rename; huỷ dọn dở dang |
| Offline gói thiếu tài nguyên | mở offline trắng | Lưu manifest tài nguyên + kiểm tra khi lưu; test bằng cách tắt Wi-Fi (`wifi`/airplane) rồi mở lại |
| Flash/rebuild khi chưa xác nhận | mất dữ liệu/người dùng không muốn | Không tự flash; chỉ chuẩn bị lệnh + hash ảnh, chờ xác nhận; rootfs initramfs nên reboot sẽ mất hot-swap |
| Media kéo giấy phép độc quyền | codec H.264/AAC/DRM | Theo Q5: mặc định không decode trong browser; không thêm ffmpeg/codec độc quyền nếu chưa chốt giấy phép |
| Xung đột với agent khác | ZCode cùng sửa shell/rootfs | Append-only changelog, không revert; đọc lại file trước khi sửa; giới hạn file chạm tới |

**Tiêu chí nghiệm thu (Exit Gate)**

1. **Shell**: app `NovaBrowser` xuất hiện trong danh sách app (tile + tên),
   mở từ tile chạy `/usr/bin/novabrowser`; Home → shell hiện đúng, Recents
   mở lại đúng tab/PID (hoặc hành vi đã ghi rõ); vuốt ngang thanh đáy đổi app
   hoạt động; Home Indicator + safe area không đè lên toolbar/nội dung.
2. **Bàn phím/cử chỉ**: omnibox + form dùng bàn phím OS Telex gõ tiếng Việt;
   clipboard copy/paste văn bản trang; phím 116 thoát sạch, shell không lỗi
   DRM.
3. **Download**: tải file (local fixture + URL thật) vào thư mục tải; hiện
   tiến trình, tạm dừng tiếp tục, huỷ, mở bằng app hệ thống, file `.part`
   được dọn; kiểm tra dung lượng trống trước khi tải.
4. **Font + giấy phép**: font tiếng Việt hiển thị đúng (ảnh PPM đối chiếu);
   `docs/third-party-licenses.md` liệt kê đủ font + crate + nguồn + giấy phép;
   script/CI kiểm tra mọi file font trong gói có mặt trong manifest; không có
   font pixel.
5. **Reader/Offline**: reader mode trích đúng nội dung bài wiki/example;
   lưu offline → tắt mạng (tắt Wi-Fi hoặc chặn DNS kiểm chứng) → mở lại từ
   Offline hiển thị đủ chữ + ảnh; cache đĩa có giới hạn và xoá được.
6. **Media**: theo Q5 — nếu chọn A: bấm link video/audio mở app phát hiện có
   hoặc tải xuống, ghi rõ “không phát trong trình duyệt”; nếu chọn B: ít nhất
   một định dạng audio + một ảnh động phát/ hiển thị được trong tiến trình
   `novabrowser-media`, có đo CPU/RSS.
7. **Ổn định & hiệu năng**: 30 phút soak không crash; báo cáo RSS/CPU/năng
   lượng (pin tụt %/30 phút) trên máy; so với baseline `nova-browser` (nếu
   chạy được) hoặc số Phase 1.
8. **Đóng gói**: `tools/novabrowser/scripts/build.sh` + `make_rootfs.sh` (khi
   được duyệt thêm) tạo rootfs có `/usr/bin/novabrowser` + app.conf; **chưa
   flash** trừ khi người dùng xác nhận; ghi hash ảnh nếu đã build; cập nhật
   tài liệu, CHANGELOG, memory; không commit/push.

## 5. Prompt con cho Phase 0 (copy sang phiên mới)

Dùng nguyên khối dưới đây làm yêu cầu cho phiên tiếp theo; **chỉ làm Phase 0**,
không làm sang Phase 1–3.

````text
Bạn là kỹ sư Rust senior làm việc trên repo NovaLinux tại D:\os-system\LinuxViolet
(Git Bash: /d/os-system/LinuxViolet). Hãy triển khai CHỈ Phase 0 của lộ trình
tài liệu docs/NOVABROWSER_ROADMAP.md: dựng workspace mới `tools/novabrowser/`
(MVP trình duyệt Rust), KHÔNG làm Phase 1–3 và KHÔNG đụng trình duyệt hiện có.

BỐI CẢNH BẮT BUỘC ĐỌC TRƯỚC:
- docs/NOVABROWSER_ROADMAP.md (lộ trình, ma trận crate, ngân sách, gate Phase 0)
- tools/browser-rs/ (khuôn tham khảo: scripts/build.sh, .cargo/config.toml,
  crates/browser-ui/build.rs, native/vui.c, crates/nova-browser/src/main.rs,
  debug channel /opt/state/debug/appcmd). KHÔNG sửa bất kỳ file nào trong đây.
- docs/browser.md, docs/BROWSER_AUDIT.md, docs/ARCHITECTURE.md (app model:
  không compositor, app sở hữu DRM/KMS fullscreen; đóng fd 3..1024 cho con;
  after_app + SIGSTOP).
- tools/ui-kit/nova-ui.h, nova-home-indicator.h, nova-scroll.h, nova-kb.h.
- build/make_rootfs.sh chỉ ĐỌC để biết quy ước, KHÔNG sửa ở Phase 0.

RÀNG BUỘC CỨNG:
- Rust workspace Cargo mới tại tools/novabrowser với members:
  novabrowser-common, novabrowser-net, novabrowser-gpu, novabrowser-tab,
  novabrowser-ui (binary tên `novabrowser`, KHÔNG phải nova-browser).
- Không Chromium/Blink/V8, không Firefox/Gecko, không Servo/Blitz, không JS
  engine, không tokio/hyper/reqwest, không wgpu ở Phase 0.
- novabrowser-tab KHÔNG được phụ thuộc novabrowser-net/rustls/socket.
- novabrowser-net chỉ HTTP/1.1 + TLS rustls (ring, webpki-roots): GET, header,
  chunked, redirect (tối đa 5), timeout 15 s, giới hạn kích thước ~8 MB/trang,
  cookie jar RAM, cache RAM, DNS hệ thống (fallback /etc/resolv.conf nếu cần).
  TUYỆT ĐỐI không có cờ bỏ qua xác thực chứng chỉ.
- novabrowser-tab: parser HTML tối giản (html5gum) + DOM nhỏ + layout 1 cột
  (title, h1-h3, p, br, hr, ul/ol/li, strong/em, a, img, blockquote); bỏ
  script/style; decode PNG (png) + JPEG (zune-jpeg), giới hạn 4096x4096 px,
  8 MB/ảnh; vẽ chữ tiếng Việt có dấu bằng text của nova-ui (Roboto) hoặc
  font OFL nhúng — KHÔNG dùng font pixel; trả Frame RGBA 1080x~2100 + chiều
  cao tài liệu; cuộn dọc.
- novabrowser-gpu: CPU raster (Canvas RGBA, blit, damage rect), không phụ thuộc
  ngoài; present qua shim C `native/vui.c` (chép khuôn browser-rs, bỏ phần
  không cần; build.rs biên dịch bằng aarch64-linux-gnu-gcc-12 khi target
  bắt đầu bằng aarch64, bỏ qua trên host).
- novabrowser-ui: cửa sổ fullscreen 1080x2340 (DRM/KMS qua shim); chrome kiểu
  app Nova (status bar + toolbar dưới: Back/Forward, omnibox, đếm tab, menu);
  màn New Tab đơn giản; omnibox nhập URL/tìm kiếm (dùng bàn phím ảo tối giản
  hoặc nova-kb; chưa cần Telex); tab mới/đóng/chuyển; lưu và khôi phục phiên
  (/opt/state/novabrowser/session.json, ghi atomic); lịch sử xem/xoá/mở
  (history.json); thanh tiến trình + nút Dừng (huỷ fetch); báo lỗi rõ:
  mất mạng, TLS, timeout, "Đồng hồ chưa đồng bộ" khi SystemTime < 2024.
  Debug: đọc /opt/state/debug/appcmd với các lệnh `tap x y`, `scroll dy`,
  `type <text>`, `open <url>`, `back`, `forward`, `reload`, `tab new|close|next`,
  `dump`, `quit`; ghi /opt/state/debug/novabrowser.txt các dòng
  `state= url= title= tabs= active= loading= err= rss_kb=`
  và /opt/state/debug/dump.txt (lịch sử, tab, text trang).
- Tệp fixtures/: basic.html (tiếng Việt có dấu), image.png, image.jpg,
  slow.html, big.html, tls/ (chứng chỉ tự ký cho test từ chối).
- scripts/build.sh (WSL: cargo build --release --target aarch64-unknown-linux-gnu
  + ghi sha256/kích thước), scripts/host-test.sh (cargo test trên host, bỏ shim),
  scripts/deploy.sh (dùng tools/ssh-exec.py; xem cách browser-rs deploy).
- KHÔNG sửa tools/browser-rs, tools/shell*, build/make_rootfs.sh, init.
  KHÔNG flash, KHÔNG commit/push. Hot-swap binary test lên máy qua SSH là được
  (ghi rõ file nào đổi trên máy).

QUY TRÌNH LÀM:
1. Đọc tài liệu + khuôn browser-rs trước khi viết code; ghi kế hoạch ngắn.
2. Tạo workspace, viết code, test host (unit test URL parse, HTTP chunked,
   cookie, redirect, HTML parser/layout, history/session store, TLS local
   self-signed bằng fixtures/tls).
3. Build aarch64 trong WSL (nếu WSL bị chặn, dựng bằng cargo với target nếu
   môi trường cho phép; ghi rõ trở ngại thay vì bỏ qua). Kiểm `file` ELF
   aarch64 static; `cargo tree` không có crate cấm; tab không kéo net/rustls.
4. Deploy lên máy qua SSH, chạy và kiểm chứng trên thiết bị thật:
   - Mở fullscreen; chạm/nhập URL example.com (HTTPS xác thực), xem title +
     text; fixture local qua HTTP (dùng python http.server trên máy hoặc
     máy build nếu mạng cho phép); ảnh PNG/JPEG hiển thị; cuộn tới cuối (so
     hash frame trước/sau); tab mới/đóng/chuyển; lịch sử; back/forward;
     reload; stop trên slow.html; certificate tự ký bị từ chối.
   - Đo: thời gian mở example.com tới frame đầu, VmRSS, CPU 5 s rảnh, bằng
     chứng trong báo cáo (kèm ảnh PPM chụp màn hình nếu có thể).
   - Lưu ý vận hành: shell đang giữ DRM; cách launch tin cậy là đặt
     /usr/bin/novabrowser + /opt/apps/novabrowser/app.conf (NAME=..., EXEC=...)
     để shell quét và mở từ tile, hoặc theo cách đã dùng cho nova-browser
     trong docs/browser.md; màn hình tự tắt sau 60 s và lệnh debug đầu tiên
     có thể bị nuốt (xem docs/nova-ai.md).
5. Nếu gặp lỗi: ghi nguyên văn lỗi, nguyên nhân gốc, cách sửa vào báo cáo;
   không bỏ qua tiêu chí nào. Gate nào không đạt thì nói thẳng là chưa đạt
   và nêu bằng chứng, không đánh dấu đạt khống.

ĐẦU RA PHẢI CÓ:
- Code trong tools/novabrowser; tests; fixtures; scripts.
- docs/novabrowser-phase0-report.md: môi trường build, sha256/kích thước
  binary, bảng đối chiếu từng mục Exit Gate Phase 0 (đạt/chưa đạt + bằng
  chứng lệnh + số đo), lỗi gặp phải, giới hạn còn lại, cách launch/debug.
- Cập nhật append-only: CHANGELOG.md, CHANGELOG/YYYY-MM-DD.md,
  .workbuddy-ai/memory/YYYY-MM-DD.md (và bản trong VQEAFEngine nếu có),
  docs/README.md thêm link; không sửa/xoá mục cũ.
- Báo cáo cuối ngắn gọn: đã làm gì, gate nào đạt/chưa đạt kèm số đo, file
  đã đổi, việc còn lại cho Phase 1 (chưa làm).
````

## 6. 5 câu hỏi chốt cấu hình (trả lời trước khi build Phase 0/1)

| # | Câu hỏi | Lựa chọn | Đề xuất mặc định |
|---|---|---|---|
| **Q1** | **Mục tiêu web của v1?** (quyết định ngân sách RAM, có JS hay không, lõi Phase 1) | **A.** Trang tĩnh/đọc: HTML + CSS cơ bản + ảnh, không JS — nhẹ, chắc, RSS thấp. **B.** A + JS nhẹ (Boa) cho script/form đơn giản, không SPA/YouTube/DRM. **C.** Web hiện đại (SPA, JS nặng) — buộc phải có JS engine thật (Servo/SpiderMonkey), build nặng, RAM cao, khó trên máy CPU-only | **B**: đọc báo/wiki/trang tĩnh + script đơn giản; C chỉ khi bạn chấp nhận RSS/binary lớn và thời gian build dài; ghi rõ “không phải Chrome thay thế” |
| **Q2** | **Kiến trúc đích & nền tảng build?** (target, toolchain, nơi build) | **A.** Chỉ thiết bị `aarch64` (`aarch64-unknown-linux-gnu` + `crt-static` + `aarch64-linux-gnu-gcc-12`, build trong WSL như `browser-rs`), host `x86_64` chỉ để test logic. **B.** Thêm đích `x86_64` Linux chạy thật (PC/VM) làm môi trường phát triển. **C.** Chuyển sang `aarch64-unknown-linux-musl` (cần toolchain musl mới, lệch với repo) | **A** (đúng quy ước repo và đã có sẵn `browser-rs`); nếu bạn muốn phát triển nhanh trên PC, chọn **B** kèm kế hoạch test host/headless |
| **Q3** | **Chiến lược JS/Wasm?** (có được dùng SpiderMonkey/Boa/Wasmtime không) | **A.** Không JS/Wasm (renderer tĩnh). **B.** Boa JS thuần Rust (nhẹ, chưa đủ Web API). **C.** Servo + SpiderMonkey (JS thật; mã Mozilla MPL-2.0, **không phải Gecko** nhưng cùng tổ chức — cần bạn xác nhận có vi phạm ràng buộc “không Firefox/Gecko” hay không). **D.** Chỉ Wasm (Wasmtime), không JS | **B** (nếu Q1 = B); **A** nếu muốn tuyệt đối nhẹ; nếu chọn **C**, cần trả lời rõ “đồng ý dùng SpiderMonkey (MPL-2.0) hay không” và chấp nhận build/ RAM lớn; **D** không cần cho v1 |
| **Q4** | **Compositor protocol / cách trình bày?** | **A.** Một tiến trình UI sở hữu DRM/KMS fullscreen qua shim `nova-ui` (đúng kiến trúc app Nova hiện tại: không compositor/WM), frame CPU raster blit; Phase 2 mới tách tiến trình gpu/shm. **B.** Tiến trình `novabrowser-gpu` riêng + shared memory (memfd) + fence ngay từ đầu (phức tạp hơn, tiền đề sandbox). **C.** `wgpu` (Vulkan/GLES) — **hiện không chạy được trên violet** (kgsl, rootfs không có Mesa/Vulkan/ICD), chỉ khả thi nếu sau này nâng kernel/port Mesa | **A** cho Phase 0–1, thiết kế interface `Surface` để Phase 2 chuyển sang **B** (shm + tiến trình riêng); `wgpu` tắt, ghi rõ “chưa hỗ trợ” |
| **Q5** | **Media codec?** (phát audio/video trong trình duyệt) | **A.** Không decode trong trình duyệt v1: link media mở app phát hiện có (`nova-video`/`nova-music`) hoặc tải xuống. **B.** Decode phần mềm giới hạn trong tiến trình `novabrowser-media` (WAV/MP3/Opus/Vorbis + ảnh động GIF/WebP; video VP8/VP9/AV1 sau) — tự viết/thư viện thuần Rust, theo dõi giấy phép. **C.** Codec đầy đủ H.264/AAC/DRM — cần ffmpeg (LGPL/GPL) và Widevine (độc quyền) → **không nên/không làm** | **A** cho v1 (an toàn giấy phép, nhẹ); cân nhắc **B** ở Phase 3 chỉ khi Q1 chọn B/C và có thời gian đo hiệu năng; loại **C** |

> Sau khi người dùng trả lời 5 câu này (hoặc xác nhận mặc định), ghi câu trả
> lời vào đầu `docs/novabrowser-roadmap-decisions.md` (append-only) trước khi
> chạy prompt Phase 0; các phase sau phải tuân theo quyết định đó.

## 7. Quy ước chống gãy chung

1. Một phiên = một phase; không mở phase sau khi Gate trước chưa có báo cáo
   đạt (hoặc quyết định hạ phạm vi có ghi rõ).
2. Mọi phase đều có: `scripts/build.sh` + `host-test.sh`, báo cáo đo trên
   máy (`docs/novabrowser-phaseN-report.md`), ảnh PPM/hash làm bằng chứng,
   cập nhật CHANGELOG + daily + memory.
3. Không sửa `tools/browser-rs`, `tools/browser`, `nova-shell` ngoài phạm vi
   được ghi trong phase; không revert thay đổi của agent khác; tệp CRLF/LF
   vá bằng Python binary mode.
4. Thêm crate mới phải: ghim version, ghi giấy phép vào sổ, kiểm
   `cargo tree` không kéo engine cấm, đo ảnh hưởng kích thước/RSS.
5. Không flash boot/recovery nếu chưa có xác nhận người dùng; rootfs là
   initramfs nên hot-swap mất sau reboot — luôn ghi rõ trạng thái bền.
