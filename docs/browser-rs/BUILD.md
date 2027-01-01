# Nova Browser Core — Build

Ngày: 2027-01-01 (đã build và chạy trên máy thật)

## 1. Yêu cầu

| Thành phần | Phiên bản dùng để build |
|---|---|
| Rust/cargo | 1.100.1 (`rustup target add aarch64-unknown-linux-gnu`) |
| Linker ARM64 | `aarch64-linux-gnu-gcc-12` (đã ghi trong `tools/browser-rs/.cargo/config.toml`) |
| Mạng | cần tới crates.io (`cargo build --offline` thất bại: `no matching package named 'html5ever'`). Nếu WSL mất DNS: `printf 'nameserver 8.8.8.8\nnameserver 1.1.1.1\n' > /etc/resolv.conf` |
| Hệ điều hành build | WSL Ubuntu trên máy phát triển (đường dẫn `/mnt/d/os-system/LinuxViolet`) |

Không cần Chromium/Blink/CEF/Electron/QtWebEngine, không cần GTK, không cần
X11. Không cần `aarch64-linux-musl-gcc`: bản ARM64 build tĩnh glibc
(`-C target-feature=+crt-static`) chạy trực tiếp trên rootfs Alpine/musl của
thiết bị.

## 2. Dependency

`tools/browser-rs/Cargo.toml`:

```toml
tokio      = { version = "1", features = ["rt-multi-thread","macros","time","net"] }
reqwest    = { version = "0.12", default-features = false,
               features = ["rustls-tls","gzip","brotli","deflate","cookies","charset","http2"] }
url         = "2"
html5ever   = "0.27"
markup5ever_rcdom = "0.3"
taffy       = "0.16"          # dự phòng cho layout flex/grid, chưa dùng (cargo cảnh báo unused)
tiny-skia   = "0.11"
ab_glyph    = "0.2"

[build-dependencies]
cc          = "1"
```

`build.rs` biên dịch QuickJS-ng có sẵn trong repo (`tools/browser/vendor/quickjs.c`,
`dtoa.c`, `libregexp.c`, `libunicode.c`) cùng mini-DOM `tools/browser/js.c` thành
thư viện tĩnh `novaquickjs` và link vào binary. Nhờ vậy không cần crate JS ngoài
và vẫn dùng đúng runtime đã kiểm chứng của `nova-browser-c`. Khi cross-compile,
`.cargo/config.toml` đặt `CC_aarch64_unknown_linux_gnu=aarch64-linux-gnu-gcc-12`
và `AR_aarch64_unknown_linux_gnu=aarch64-linux-gnu-ar`.

`tools/browser-rs/assets/DejaVuSans.ttf` (759.720 B) và `DejaVuSans-Bold.ttf`
(708.920 B) được `include_bytes!` vào binary (giấy phép Bitstream Vera/DejaVu,
tự do); không cần fontconfig trên máy.

Không có crate nào kéo theo nhân trình duyệt Chromium.

## 3. Lệnh build

```bash
# trên WSL
cd /mnt/d/os-system/LinuxViolet/tools/browser-rs

./build.sh --host        # x86_64, cho test nhanh
./build.sh               # aarch64-unknown-linux-gnu, tĩnh (crt-static)

./test.sh                # cargo test --release + smoke https://example.com
```

`./build.sh` tương đương:

```bash
RUSTFLAGS="-C target-feature=+crt-static" \
  cargo build --release --target aarch64-unknown-linux-gnu
```

`crate-type = ["rlib", "staticlib"]` nên cùng lần build sinh thêm
`target/aarch64-unknown-linux-gnu/release/libnova_browser.a` (~94 MB) để shell C
link vào (xem `docs/browser-rs/API.md` §4b). Kiểm tra nhanh ABI:

```bash
aarch64-linux-gnu-gcc-12 -static -O1 -o ffi_test ffi_test.c \
  target/aarch64-unknown-linux-gnu/release/libnova_browser.a -lpthread -ldl -lm
```

Kết quả: `target/aarch64-unknown-linux-gnu/release/nova-browser`,
ELF 64-bit LSB pie executable, ARM aarch64, 8.473.664 byte, tĩnh (kể cả font nhúng và QuickJS).

Ghi chú: bản `target=aarch64-unknown-linux-musl` **không** dùng được vì máy
build không có `aarch64-linux-musl-gcc` (cc-rs báo lỗi tìm trình biên dịch).

## 4. Đưa lên máy và chạy thử

```bash
export PHONE_HOST=192.168.0.7
python tools/ssh-exec.py put tools/browser-rs/target/aarch64-unknown-linux-gnu/release/nova-browser /tmp/nova-browser
python tools/ssh-exec.py run 'chmod +x /tmp/nova-browser; /tmp/nova-browser https://example.com'
```

## 5. Đóng gói vào rootfs

`build/make_rootfs.sh` chép sẵn bản build vào ảnh:

```bash
NOVA_RS_BIN=/mnt/d/os-system/LinuxViolet/tools/browser-rs/target/aarch64-unknown-linux-gnu/release/nova-browser
install -m 0755 "$NOVA_RS_BIN" "$RF/usr/bin/nova-browser"
```

Nếu file chưa có, script chỉ in `WARN` và bỏ qua — ảnh vẫn build được.
`tools/browser-rs/package.sh <rootfs>` dùng khi muốn cài tay vào một rootfs
đã dựng sẵn (cần chạy `./build.sh` trước).

Sau khi build rootfs, `nova-browser-c` **vẫn** có trong ảnh; chỉ xoá sau khi
bản Rust vượt kiểm thử chấp nhận.

## 6. Kiểm tra nhanh không cần máy thật

```bash
# host
target/release/nova-browser https://example.com
target/release/nova-browser --text https://example.com
target/release/nova-browser --png https://example.com out.png
cargo test --release
```
