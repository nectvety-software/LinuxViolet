# Nova AI — chatbox + AI Agent + MCP trên model cục bộ

Ứng dụng hệ thống `nova-ai` là chatbox tiếng Việt chạy hoàn toàn trên điện
thoại, dùng model GGUF đã có sẵn trong `/opt/model` (không cần mạng/PC), kèm
một **AI Agent** gọi công cụ hệ điều hành/thiết bị và một **MCP server**
(`nova-mcp`, JSON-RPC 2.0) phơi cùng bảng công cụ đó cho mọi MCP client nội bộ.

- Binary: `/usr/bin/nova-ai` (C tĩnh aarch64, `nova-ui` + `nova-status` +
  `nova-kb`/`nova-clipboard`, cùng kiểu với `nova-iot` / `nova-weather`),
  `/usr/bin/nova-mcp` (C tĩnh aarch64, không phụ thuộc UI).
- Mã nguồn: `tools/nova-ai/`.
- Hiển thị trong shell với tên **Nova AI** (id builtin `ai`, tile pastel
  mint `ai` trong `tools/launcher/icons/nova_app_icons.h`, 22 icon); Control
  Center nhãn **Nova AI** (tile `assistant`) trỏ tới cùng app.
- Build vào rootfs bởi `build/make_rootfs.sh` (khối `Nova AI`) và
  `tools/build-ui.sh` (khối `Nova AI chatbox + agent, and the nova-mcp`).

## Model cục bộ

| Thành phần | Giá trị |
|---|---|
| Model | `/opt/model/DeepSeek-V4-Pro-Qwen3.5-4B-UNCENSORED-heretic.Q2_K.gguf` (~1,96 GB, 4B, lượng tử Q2_K, trên userdata — sống qua flash) |
| Runtime | `/usr/bin/llama-server` (llama.cpp tĩnh aarch64, build từ `/root/llama-preui`) |
| Endpoint | `127.0.0.1:8080` (OpenAI-style `/v1/chat/completions`, stream SSE) |
| Tham số `init` | `-c 4096 -t 6 -np 1` (một slot, 6 luồng; nhiều luồng làm máy nóng) |
| Tốc độ đo được | prefill ≈ 2,4 tok/s, sinh ≈ 1,7–1,9 tok/s (CPU SD675) |
| Bật/tắt | Bật mặc định khi có `llama-server` + `/opt/model/*.gguf`; tạo `/opt/state/ai_disabled` để tắt server và `nova-mcp` lúc boot (server giữ ~3 GB RSS, ~1 A idle drain) |

Vì model Q2_K khá “mong manh” khi theo chỉ dẫn gọi công cụ, Nova AI **không
phó mặc việc nhận diện yêu cầu thiết bị cho model**: câu hỏi về OS/thiết bị
được định tuyến tất định bằng `ai_intent.c` (trả lời tức thì, không gọi LLM);
chỉ câu hỏi tự do mới gửi tới `llama-server`.

## Kiến trúc

```
tools/nova-ai/
  main.c        UI chatbox: app bar (pill Agent, nút xoá), bong bóng, thẻ công cụ,
                sheet xác nhận, thanh nhập + bàn phím Telex, kênh debug
  ai_agent.c/h  vòng một lượt: thử router → gọi MCP/chạy công cụ → ghép câu trả lời;
                nhánh chat gọi llama-server (3 lần thử với 3 style prompt), bộ lọc
                reply_is_good(), câu trả lời dự phòng, abort giữa lượt
  ai_intent.c/h router từ khoá tiếng Việt/Anh (bỏ dấu, gộp dấu câu/khoảng trắng),
                chuẩn hoá "Wi-Fi" → "wi fi"; xuất thêm ai_text_fold()
  ai_tools.c/h  bảng công cụ thiết bị/OS (xem bảng dưới) — dùng chung cho app và MCP
  ai_mcp.c/h    lõi MCP không phụ thuộc transport: mcp_handle() cho initialize,
                tools/list, tools/call (dùng bởi nova-mcp)
  ai_parse.c/h  đọc marker gọi công cụ do model tự sinh ([CALL tên {json}])
  ai_json.c/h   bộ đệm JSON, escape, dựng/đọc chuỗi JSON đơn giản
  ai_http.c/h   HTTP client (stream SSE) + tiện ích TCP
  nova-mcp.c    MCP server độc lập: --stdio | --listen [[host:]port] [--daemon],
                --list-tools, --call NAME [ARGS_JSON], --version
```

Luồng một lượt trong `ai_agent.c`:

1. **Agent mode** (`/opt/state/ai_agent`, mặc định bật; pill trên app bar đổi
   qua lại và ghi file): gọi `ai_intent_route()`. Nếu có route → kết nối
   `nova-mcp` (trừ khi tool chạy cục bộ), chạy từng công cụ qua MCP
   `tools/call`, công cụ cần xác nhận (`exec`, `write_file`) dừng ở
   **Confirm** chờ người dùng bấm *Cho phép* / *Huỷ*; sau đó
   `compose_tool_reply()` ghép kết quả thành câu trả lời tiếng Việt.
2. Không có route (hoặc Agent tắt) → nhánh chat: gửi tới `llama-server` kèm
   lịch sử gần nhất (ngân sách ký tự `PROMPT_CHAR_BUDGET`), đọc stream để hiện
   dần; thử tối đa 3 lần (`CHAT_ATTEMPTS`, đổi style/temperature); lọc câu trả
   lời rỗng/lặp/vô nghĩa bằng `reply_is_good()`, nếu vẫn hỏng trả `FALLBACK_REPLY`.
3. Nút **Dừng** (đổi thành nút đỏ khi đang bận) đặt cờ abort: dừng stream/lượt,
   pha `aborted`, hiện ghi chú “Đã dừng tạo câu trả lời.” trong hội thoại.

## Router tất định (`ai_intent.c`)

`ai_intent_route(question, out, max)` trả về 0..max lời gọi công cụ. Văn bản
được `ai_text_fold` (chữ thường, bỏ dấu tiếng Việt, ký tự không phải chữ/số →
khoảng trắng, gộp khoảng trắng) nên “Mạng Wi-Fi thế nào?”, “kiem tra wifi”,
“PIN CÒN BAO NHIÊU” đều khớp.

| Nhóm câu hỏi | Công cụ |
|---|---|
| pin, sạc, nhiệt độ pin (“Pin còn bao nhiêu?”, “pin”) | `battery` |
| thông tin máy, CPU, RAM, uptime, ngày giờ | `device_info`, `datetime`, `settings` |
| Wi-Fi, mạng, SSID, IP (“Mạng Wi-Fi thế nào?”) | `wifi_status` |
| Bluetooth | `bluetooth_status` |
| USB cắm ngoài | `usb_devices` |
| thiết bị IoT / ESP32 đã lưu | `iot_devices` |
| liệt kê thư mục, đọc tệp | `list_dir`, `read_file` |
| đổi cài đặt: độ sáng, giao diện tối/sáng, xoay, cỡ chữ, AI endpoint | `settings` (`get`/`set`) |
| chạy lệnh shell (“Chạy lệnh …”) | `exec` (cần xác nhận) |
| ghi tệp | `write_file` (cần xác nhận) |
| ứng dụng đã cài | `apps` |

Câu hỏi không khớp route nào (kiến thức chung, hội thoại tự do) → trả về 0 và
đi nhánh chat llama-server.

## Bảng công cụ (`ai_tools.c`)

Đăng ký trong `TOOLS[]`; mỗi công cụ có tên, mô tả, JSON schema tham số, cờ
`confirm` (1 = bắt buộc hỏi người dùng trong UI app; gọi qua `nova-mcp` thì
client tự quyết định) và hàm xử lý.

| Công cụ | Tham số | Xác nhận | Ý nghĩa |
|---|---|---|---|
| `battery` | — | không | mức pin, trạng thái sạc, nhiệt độ, điện áp |
| `device_info` | — | không | model, OS, uptime, CPU, RAM, lưu trữ, pin |
| `wifi_status` | — | không | SSID đang kết nối, tín hiệu, IP (wlan0) |
| `bluetooth_status` | — | không | bộ thu phát Bluetooth (`hci*`) |
| `usb_devices` | — | không | thiết bị USB đang cắm (sysfs) |
| `list_dir` | `path` | không | liệt kê thư mục |
| `read_file` | `path`, `max_bytes` (mặc định 3000) | không | đọc tệp văn bản |
| `write_file` | `path`, `content` | **có** | ghi tệp trong `/opt/state/`, `/tmp/`, `/root/` |
| `exec` | `command`, `timeout_ms` (mặc định 8000) | **có** | chạy lệnh shell, trả đầu ra + mã thoát |
| `apps` | — | không | ứng dụng hệ thống + `.qeapp` đã cài |
| `settings` | `action` (`get`/`set`), `key` (`brightness`, `theme`, `rotation`, `font_scale`, `ai_endpoint`), `value` | không | đọc/đổi cài đặt |
| `iot_devices` | — | không | thiết bị IoT đã lưu (`/opt/state/iot_devices`) |
| `datetime` | — | không | ngày giờ thiết bị |

Kết quả công cụ được cắt tối đa `TOOL_RESULT_CAP` ký tự; thẻ công cụ trong UI
hiện nhãn, thời gian chạy (`ms`), đường đi (`MCP` hay cục bộ) và trạng thái
(chờ / xong / lỗi / bị huỷ).

## MCP server `nova-mcp`

- Transport: **stdio** (mặc định, `--stdio`) hoặc **HTTP** trên loopback
  `--listen [[host:]port]` (mặc định `127.0.0.1:7331`, `--daemon` tự tách
  tiến trình; nếu cổng đã bận thì thoát 0 — “đã phục vụ sẵn”).
- Giao thức: JSON-RPC 2.0, `initialize` / `notifications/initialized` /
  `tools/list` / `tools/call`, `ping`; mỗi kết nối được xử lý bởi tiến trình
  con (`fork`), lỗi trả về theo chuẩn JSON-RPC.
- Công cụ: đúng bảng `TOOLS[]` ở trên (mô tả lấy từ `ai_tools.c`, schema JSON
  nguyên văn).
- `init` chạy `/usr/bin/nova-mcp --listen 127.0.0.1:7331 --daemon` lúc boot
  (trừ khi có `/opt/state/ai_disabled`).
- Dùng tay:
  ```sh
  nova-mcp --list-tools
  nova-mcp --call battery
  nova-mcp --call wifi_status '{}'
  nova-mcp --call list_dir '{"path":"/opt/state"}'
  ```
- Endpoint app dùng đọc từ `NOVA_MCP_ENDPOINT` → `/opt/state/mcp_endpoint` →
  mặc định `127.0.0.1:7331`. App không kết nối được MCP vẫn chạy công cụ cục
  bộ (`via_mcp=0` trong dump) để không mất chức năng.

## Giao diện (`main.c`)

- **App bar** (cao `sbh+64dp`): nút Back (`tap` góc trái đóng app), tiêu đề
  **Nova AI**, phụ đề trạng thái (thời gian đang chạy khi bận, tên model/kết
  nối khi rảnh), pill **Agent** (nền `accent_soft` khi bật, `tap` đổi
  `/opt/state/ai_agent`), nút **xoá hội thoại** (về màn hình chào).
- **Màn hình chào**: đĩa accent + glyph, tiêu đề, phụ đề, các chip gợi ý bấm
  nhanh (“Pin còn bao nhiêu?”, “Mạng Wi-Fi thế nào?”, …).
- **Hội thoại**: bong bóng người dùng (nền accent, chữ đậm tối), bong bóng
  trợ lý (nền `surface_hi`), thẻ công cụ (viền theo trạng thái: chờ `dim`,
  xong `done`, lỗi `danger`, cần xác nhận `warn`), bong bóng ghi chú (dừng).
  Tự cuộn xuống cuối, kéo để cuộn lại; thanh cuộn mảnh.
- **Sheet xác nhận** (công cụ `exec`/`write_file` trong chế độ Agent): tiêu
  đề, tên công cụ + đối số, ghi chú an toàn, hai nút **Huỷ** (trái) và **Cho
  phép** (phải).
- **Thanh nhập**: ô nhập + nút **Gửi** (accent) / **Dừng** (danger khi đang
  bận); chạm ô nhập mở bàn phím Telex dùng chung (`nova-kb`, lưu
  `/opt/state/kb_vi`), nút gửi trên bàn phím gửi luôn nội dung.
- Màu dùng token `nova-ui.h` (theme tối/sáng theo hệ thống): bg `0f1317`,
  panel `20262e`, surface_hi `171c22`, accent `2bb095`, accent_soft `14352f`,
  danger `ff5d5d`, warn `f3b34d`, done `37c994`.
- Trạng thái hội thoại chỉ nằm trong RAM (đóng app là mất); cấu hình nằm ở
  `/opt/state`.

## Tệp trạng thái và biến môi trường

| Tệp / biến | Ý nghĩa |
|---|---|
| `/opt/state/ai_endpoint` (env `NOVA_AI_ENDPOINT`) | endpoint llama-server, mặc định `127.0.0.1:8080` |
| `/opt/state/mcp_endpoint` (env `NOVA_MCP_ENDPOINT`) | endpoint nova-mcp, mặc định `127.0.0.1:7331` |
| `/opt/state/ai_agent` (env `NOVA_AI_AGENT`) | `1`/`0` bật tắt chế độ Agent (mặc định bật) |
| `/opt/state/ai_tool_mode` (env `NOVA_AI_TOOL_MODE`) | chế độ gọi công cụ: `mcp`, `local`, `auto` (mặc định `auto`: ưu tiên MCP, MCP offline thì chạy cục bộ) |
| `/opt/state/ai_prompt_tools` (env `NOVA_AI_PROMPT_TOOLS`) | `1`/`0` đưa mô tả công cụ vào prompt chat |
| `/opt/state/ai_max_tokens` (env `NOVA_AI_MAX_TOKENS`) | giới hạn token sinh mỗi lượt |
| env `NOVA_AI_MAX_ITERS` | số vòng công cụ tối đa một lượt |
| env `NOVA_AI_AUTOSTART` | tự gửi câu hỏi khi mở app (dùng cho test) |
| `/opt/state/ai_disabled` | nếu tồn tại, `init` không chạy llama-server/nova-mcp |
| `/opt/state/debug/appcmd` | kênh debug của app (xem dưới) |

## Kênh debug (bản không phải host)

Ghi một dòng lệnh vào `/opt/state/debug/appcmd` (app đọc và `unlink` ngay):

| Lệnh | Tác dụng |
|---|---|
| `tap X Y` | chạm tại toạ độ màn hình 1080×2340 |
| `scroll DY` | cuộn hội thoại thêm `DY` pixel |
| `type TEXT` | chèn chữ vào ô nhập và mở bàn phím |
| `send` | gửi nội dung ô nhập |
| `dump` | ghi `/opt/state/debug/dump.txt`: trạng thái agent (`busy`, `phase`, `rc`, `attempts`, `agent`, `prompt_tools`, `mcp`, `confirm`, `status`, `error`, `input`) và toàn bộ tin nhắn (role, tool, state, `mcp`, `ms`, args, text) |
| `quit` | thoát app |

Chụp khung: `rm -f /opt/state/debug/frame.ppm; touch /opt/state/debug/want_frame`,
chờ ~1,6 s rồi lấy `frame.ppm` (P6 1080×2340). Log app: `/tmp/nova-ai.log`,
log MCP: `/tmp/nova-mcp.log`, log model: `/tmp/llama-server.log`.

## Build và triển khai

- Rootfs: `build/make_rootfs.sh` có hai khối `aarch64-linux-gnu-gcc-12 -static -Os`
  cho `nova-ai` (main + 7 module `ai_*.c`, `$VQE_UI_LIBS -lm -pthread`) và
  `nova-mcp` (`nova-mcp.c ai_mcp.c ai_tools.c ai_json.c ai_http.c`), cùng hai
  mục manifest `usr/bin/nova-ai usr/bin/nova-mcp`.
- Host UI build: `tools/build-ui.sh` → `out/ui/nova-ai`, `out/ui/nova-mcp`.
- Build nhanh bằng zig (host Windows, ra bản aarch64-linux-musl tĩnh, đã dùng
  để hot-swap/test trên máy):
  ```sh
  zig cc -target aarch64-linux-musl -static -Os -w \
    -I tools/ui-kit -I tools/vqg/engine -I tools/nova-ai \
    -o tmp/zigbuild/nova-ai \
    tools/nova-ai/main.c tools/nova-ai/ai_agent.c tools/nova-ai/ai_intent.c \
    tools/nova-ai/ai_mcp.c tools/nova-ai/ai_tools.c tools/nova-ai/ai_json.c \
    tools/nova-ai/ai_http.c tools/nova-ai/ai_parse.c \
    tools/ui-kit/nova-ui.c tools/ui-kit/nova-volume.c tools/ui-kit/nova-gesture.c \
    tools/ui-kit/nova-status.c tools/ui-kit/nova-kb.c tools/ui-kit/nova-clipboard.c \
    -lm -pthread
  zig cc -target aarch64-linux-musl -static -Os -w -I tools/nova-ai \
    -o tmp/zigbuild/nova-mcp tools/nova-ai/nova-mcp.c tools/nova-ai/ai_mcp.c \
    tools/nova-ai/ai_tools.c tools/nova-ai/ai_json.c tools/nova-ai/ai_http.c
  ```
- Shell: `tools/shell/shell_core.c` thêm builtin `{ "ai", "Nova AI" }` và nhánh
  `shell_launch` → `/usr/bin/nova-ai`; `tools/shell-vq/screens_chrome.c`
  `A_ASSIST` mở app `ai` (dự phòng `assistant`); `tools/shell-vq/screens_system.c`
  `CC_FEATURES` đổi nhãn `Trợ lý` → **Nova AI**; `tools/shell/shell_icons.c`
  thêm alias `ai` → glyph `assistant`.
- Rootfs trên máy là initramfs (tmpfs): binary hot-swap mất sau reboot cho tới
  khi build và flash ảnh boot mới (chỉ flash `boot`/`recovery` khi có xác nhận
  người dùng; không đụng `userdata`).

## Kiểm chứng (2026-12-18)

- Router host (`gcc … ai_intent.c ai_json.c`, đọc câu hỏi từ tệp UTF-8):
  “Mạng Wi-Fi thế nào?” → `wifi_status {}`; các câu pin, cài đặt get/set,
  `list_dir`, `read_file`, `exec`, `iot_devices` khớp; câu tự do → 0 lời gọi.
- Trên máy thật (hot-swap `nova-ai`, `nova-mcp --listen 127.0.0.1:7331 --daemon`,
  `llama-server -c 4096 -t 6 -np 1`):
  - chip chào “Pin còn bao nhiêu?” → thẻ công cụ `battery` + trả lời
    “Pin: 2% (đang sạc), nhiệt độ 27.2°C, 4.43 V.”
  - “Mạng Wi-Fi thế nào?” → `wifi_status` (MCP, ~555 ms) → “Wi-Fi wlan0: đã
    kết nối mạng "TOTOLINK_A720R", IP 192.168.0.7.”
  - “Thiết bị IoT nào đang kết nối?” → `iot_devices` → thông báo chưa có
    thiết bị trong `/opt/state/iot_devices`.
  - `exec`: sheet xác nhận hiện đúng; **Cho phép** chạy lệnh và trả `hi` +
    `[Mã thoát: 0]`; **Huỷ** hiện `Đã huỷ: bạn không cho phép chạy công cụ exec.`
  - Chat tự do (“Thủ đô của Pháp là thành phố nào?”): hiện bong bóng người
    dùng, bong bóng “Đang suy nghĩ…” + stream chữ, nút **Dừng** đỏ; bấm Dừng
    dừng lượt và hiện ghi chú “Đã dừng tạo câu trả lời.”
  - Pill Agent bật/tắt ghi `/opt/state/ai_agent` 1↔0; nút xoá về màn chào;
    bàn phím ảo Telex gõ `pin` → gửi → `battery`.
  - Hội thoại dài (nhiều lượt `settings`, `list_dir`, Wi-Fi, IoT) tự cuộn tới
    cuối và cuộn lại xem được tin cũ.
- **Mở từ shell** (binary `nova-shell` dựng bằng zig, sha256 `88a3c2a1…`, hot-swap
  cùng ngày):
  - `state` của shell liệt kê đủ hai mươi ứng dụng, trong đó có
    `19 ai Nova AI @builtin`.
  - Trên Home trang 2, tile mint `ai` ở hàng 0 cột 1 (tâm ≈ 420,290); chạm tile
    này mở `/usr/bin/nova-ai` (pid mới, `drm: conn=28 crtc=108 mode 1080x2340`).
  - Tile **Nova AI** trong Control Center (hàng 1 cột 2, tâm ≈ 663,1677) cũng mở
    `nova-ai`.
  - Trong ứng dụng do shell khởi chạy: gõ `pin` → gửi → thẻ công cụ `battery`
    qua MCP (`mcp=1 ms=41`) → “Pin: 2% (đang sạc), nhiệt độ 28.1°C, 4.43 V.”
- Lưu ý khi test qua kênh debug: màn hình tự tắt sau `screentimeout` (60 s);
  lệnh debug đầu tiên sau khi tắt chỉ đánh thức (bị nuốt) và shell trở về màn
  khoá (`state` → `screen=0`). Gửi một lệnh đánh thức (ví dụ `state`) rồi mới
  gửi `screen home` / `swipe` / `tap` trong cùng phiên SSH. `screen control`
  chỉ đổi màn hình, không mở phiên Control Center — hãy `swipe down` từ Home
  (`cc_open_now()`) rồi chạm toạ độ ô.
- Giới hạn đã biết: model Q2_K trả lời tự do chậm và có thể lạc đề (đã có
  retry + fallback); BLE/BT vẫn phụ thuộc `hci0` WCN3990 như các app khác;
  chưa flash ảnh boot mới trong phiên này (shell + app + init mới cần xác
  nhận flash để có sau reboot).


## Giọng nói: mic + loa (2026-12-18)

Nova AI nói và nghe trực tiếp trên máy, không cần mạng: **micro WCD937x**
(AMIC1) → `arecord` 16 kHz mono → **whisper.cpp** (`base-q5_1`, tiếng Việt)
→ router/agent như khi gõ chữ → câu trả lời → **espeak-ng** (giọng `vi`)
→ loa **TAS2563** qua `aplay -D hw:0,0`. Đường mixer lấy từ tham chiếu
`D://os-system//REDMI-NOTE-7-PRO//drives` (`drv-audio`: `wcd9375.rs`,
`tas2563.rs`, `lpass.rs`, `soundwire.rs`) — cây đó là Rust `no_std`, chỉ
tham khảo tên control/path chứ không link vào LinuxViolet.

### Giao diện

- **Nút mic** trong thanh nhập, ngay trái nút Gửi (tâm ≈ 747,2076 trên khung
  1080×2340): chạm để ghi 5 s (tự dừng sớm khi chạm lần nữa); màu nút đổi
  theo trạng thái — xám (`panel2`) rảnh, đỏ (`danger`) đang nghe, vàng
  (`warn`) đang nhận dạng, mint (`accent_soft`) đang nói; chạm khi Nova AI
  đang nói sẽ **ngắt lời**.
- **Nút loa** trên header, ngay trái pill Agent (tâm ≈ 612,173): bật/tắt đọc
  câu trả lời; trạng thái lưu `/opt/state/ai_tts` (`1` mặc định).
- **Dải trạng thái giọng nói** phía trên thanh nhập (cao 38 dp, chỉ hiện khi
  không rảnh/có thông báo): “Đang nghe… x.y/5s · chạm mic để dừng”,
  “Đang nhận dạng giọng nói…”, “Đang nói… · chạm mic để ngắt lời”, hoặc
  thông báo lỗi. Phụ đề header cũng ưu tiên trạng thái giọng nói.
- Sau khi nhận dạng xong, câu chữ được gửi vào lượt agent như gõ phím; nếu
  câu trả lời dài (`> 420` ký tự hoặc ≥ 4 dòng) TTS chỉ đọc “Đã xong. Kết
  quả khá dài, mời bạn xem trên màn hình.” để không giữ loa quá lâu.

### Kênh debug

`/opt/state/debug/appcmd` thêm các lệnh:

```
voice start | stop | cancel | tts on | tts off | say <text> | send <text>
```

`dump` bổ sung `voice=state=%d tts=%d ready=%d rec_ms=%d msg=…` và
`voice_text=…`. Trạng thái `ai_voice_info.state`: 0 rảnh, 1 đang nghe,
2 đang nhận dạng, 3 đang nói, 4 lỗi (giữ 3,5 s rồi về 0).

### Cài đặt / tệp

| Tệp | Ý nghĩa |
|---|---|
| `/opt/state/ai_tts` | `1`/`0` bật tắt đọc câu trả lời (mặc định `1`) |
| `/opt/model/ggml-base-q5_1.bin` | mô hình STT mặc định (59,7 MB, có sẵn ở `/opt` bền) |
| `/opt/model/ggml-tiny-q5_1.bin` | dự phòng (32,2 MB, kém chính xác hơn) |
| `/opt/state/ai_stt_model` | ghi đè đường dẫn mô hình |
| `/opt/state/ai_stt_prompt` | ghi đè prompt gợi ý từ vựng |
| `/opt/state/volume_state` | đọc `media` và `muted` để đặt độ lớn TTS |

Biến môi trường: `NOVA_AI_STT_MODEL`, `NOVA_AI_STT_PROMPT`,
`NOVA_AI_TTS_SPEED` (mặc định `150`), `NOVA_MIC_ADC_GAIN` (8),
`NOVA_MIC_DEC_GAIN` (84), `NOVA_SPK_LEVEL` (0).

Prompt mặc định: `Pin, Wi-Fi, Bluetooth, tệp, thư mục, danh sách, cài đặt,
ứng dụng, ngày giờ, nhiệt độ.`

### Lệnh media trên máy

```sh
nova-audio-route voice     # đặt mixer loa TAS2563 + mic WCD937x (voice|all)
nova-audio-route speaker | mic | status
arecord -D hw:0,0 -f S16_LE -r 16000 -c 1 -t wav -d 5 /tmp/nova_voice.wav
whisper-cli -m /opt/model/ggml-base-q5_1.bin -f /tmp/nova_voice.wav \
  -l vi -nt -np -t 6 -bs 1 -bo 1 --prompt "Pin, Wi-Fi, Bluetooth, tệp, thư mục, danh sách, cài đặt, ứng dụng, ngày giờ, nhiệt độ."
espeak-ng -v vi -s 150 -a 33 -w /tmp/nova_voice_tts.wav "Pin còn 2 phần trăm."
aplay -q -D hw:0,0 /tmp/nova_voice_tts.wav
```

- `nova-audio-route` chỉ gọi lại `/usr/bin/audio-route` khi `HPHL_RDAC Switch`
  chưa `On` (mỗi lần gọi ≈ 4,5 s); còn lại chỉ `tinymix -D 0 set` từng control
  (≈ 0,16 s/lệnh).
- Loa: `PRI_MI2S_RX Audio Mixer MultiMedia1 On`, `PRIM_MI2S_RX Channels One`,
  `SampleRate KHZ_48`, `Format S16_LE`, `Configuration 0`, `Amp Output Level 0`
  (control của `tas2563.3-004c`).
- Mic: `TX DEC0 MUX SWR_MIC`, `TX SMIC MUX0 ADC0`, `ADC1_MIXER Switch On`,
  `TX_CDC_DMA_TX_3 Channels One`, `TX_AIF1_CAP Mixer DEC0 On`,
  `MultiMedia1 Mixer TX_CDC_DMA_TX_3 On`, `ADC1 Volume 8`, `TX_DEC0 Volume 84`.

### Luồng xử lý (`tools/nova-ai/ai_voice.c`)

1. Luồng worker riêng (`pthread`) chạy `nova-audio-route voice` một lần lúc
   khởi động; UI không bị chặn.
2. Ghi: `arecord … -d 5 /tmp/nova_voice.wav`; `wav_stats()` đọc RIFF để lấy
   `rms`/`peak`/`ms`; **cổng im lặng** loại bản ghi khi `ms < 300 ||
   peak < 80 || rms < 12.0` → “Không nghe rõ, thử lại.” (phòng yên tĩnh đo
   rms ≈ 2,6; whisper từng bịa chữ khi không có cổng này).
3. Nhận dạng: `whisper-cli -l vi -nt -np -t 6 -bs 1 -bo 1 --prompt …`, hạn 60 s;
   `clean_stt()` gộp khoảng trắng, bỏ `[...]`/`BLANK_AUDIO`.
4. Đọc: `espeak-ng -v vi -s $NOVA_AI_TTS_SPEED -a <amp> -w /tmp/nova_voice_tts.wav`,
   trong đó `amp = 15 + media*185/100` (media 0..100 trong
   `/opt/state/volume_state`); nếu `muted=1` thì bỏ qua phát. Phát bằng
   `aplay -q -D hw:0,0` (PCM mặc định đi qua softvol `SoftMaster` đang ở mức
   thấp từ lúc mở im lặng nên nghe gần như không có; `hw:0,0` to rõ, đo
   loopback peak 8306).

### Kiểm chứng trên máy (hot-swap, 2026-12-18)

- Build zig `tmp/zigbuild/nova-ai` **273.688 B**, sha256
  `6b90fbfe8917ed6e7ab79a71fa5f01d48e6840be8c097766608cfb76752bb061`.
- `voice say Xin chào, tôi là Nova AI. Pin còn bao nhiêu phần trăm?` →
  `state=3` “Đang nói…” → loopback mic bắt được (peak 8306, rms 386).
- `voice start` rồi phát mẫu giọng “Pin còn bao nhiêu phần trăm?” qua
  `aplay -q -D hw:0,0 /tmp/pin.wav` → `state=1 rec_ms=1161` → `state=2`
  → ~12 s sau `phase=done rc=0 msgs=3`, `state=3` → `state=0`; dump:
  `[0] user "Pin còn bao nhiêu phần trăm?"`,
  `[1] tool tool=battery state=3 mcp=1 ms=42`,
  `[2] assistant "Pin: 2% (đang sạc), nhiệt độ 25.5°C, 4.43 V."`.
- “Mở danh sách tệp trong thư mục tải xuống.” → `list_dir` qua MCP
  (`ms=40`, trả lời 2115 ký tự → đọc bản rút gọn 3 s, wav 187.216 B).
- Chạm nút loa (612,173): `/opt/state/ai_tts` 1→0→1 và icon đổi; chạm mic
  (747,2076) → `state=1` rồi `state=2`; phòng yên tĩnh → `state=4`
  “Không nghe rõ, thử lại.”, `msgs=0`; `voice cancel` dừng phát ngay, không
  còn tiến trình `aplay`/`espeak-ng`.
- `voice start` khi đang nói → ngắt lời rồi ghi; câu trả lời dài không giữ
  loa quá 3 s.

### Giới hạn đã biết

- whisper `base-q5_1` đôi khi nghe nhầm từ (“danh sách” → “dân sách”); prompt
  đã thêm “danh sách” nhưng chưa hết. Model `tiny-q5_1` kém hơn rõ rệt.
- Whisper cần ~9–12 s cho câu 4–5 s (6 luồng CPU) — UI hiện “Đang nhận dạng…”.
- Giọng espeak-ng tổng hợp, monotone, không tự nhiên như TTS đám mây.
- Câu tự do vẫn cần gõ bàn phím cho chính xác (router chỉ nhận diện các ý định
  có sẵn); giọng nói hợp nhất với câu lệnh ngắn.
- **Chưa bền sau reboot:** `/usr/bin/whisper-cli`, `espeak-ng` + data,
  `nova-audio-route`, `nova-ai` mới đang ở RAM (rootfs initramfs). Script build
  đã thêm (`build/make_rootfs.sh`: overlay `usr/bin/whisper-cli`,
  `nova-audio-route`, gói `espeak-ng`/`pcaudiolib` community,
  `libgcc`/`libstdc++` main, manifest; `ai_voice.c` trong `tools/build-ui.sh`
  và `tmp/nova/build_ai.sh` dùng `tools/ui-kit/nova-home-indicator.c` +
  `nova-scroll.c`). Cần chạy lại `make_rootfs.sh` (và boot/recovery) để có
  sau reboot; ảnh boot `371e57eb…`/recovery `bd555733…` của ZCode dựng lúc
  22:55–22:59 UTC+7 **trước** thay đổi giọng nói và chưa flash.


## Nova Native services (2026-12-21)

- Native image ships `llama-server.bin` (static aarch64) + wrapper
  `/usr/bin/llama-server` (`tools/nova-ai/llama-server.sh`) which picks the
  first `.gguf` in `/opt/model` and honors `-m` pass-through.
- `init.toml` starts `[service.llama]` (`--host 127.0.0.1 --port 8080 -c 4096
  -t 6 -np 1`, after `netd`, restart on-failure) and `[service.mcp]`
  (`nova-mcp --listen 127.0.0.1:7331`, restart always).
- `ai_agent.c` falls back to `/opt/llama/llama-server` and reports missing
  binary/model immediately instead of waiting 180 s.


## Offline voice trên NovaLinux OS native (2026-12-21)

- **Stack:** `nova-audio-route voice` (đặt mixer loa TAS2563 + mic WCD937x)
  → `/usr/bin/arecord` (Rust native, raw ALSA) → `/usr/bin/whisper-cli`
  (static aarch64, model `/opt/model/ggml-base-q5_1.bin`) → agent
  `nova-ai` → `/usr/bin/espeak-ng` (wrapper) → `/usr/bin/aplay` (Rust native).
  Bàn phím dùng `/usr/bin/nova-kb-voice` (static) cho nút mic trên toolbar.
- **Đóng gói trong initramfs (`NATIVE_GUI=1`):**
  - `/usr/bin/whisper-cli` (2.197.648 B), `/usr/bin/nova-kb-voice`
    (46.304 B): static aarch64 từ legacy rootfs.
  - `/usr/bin/espeak-ng`: wrapper POSIX shell đặt
    `LD_LIBRARY_PATH=/usr/lib/nova-voice` và `ESPEAK_DATA_PATH=/usr/share`,
    exec `/usr/lib/nova-voice/espeak-ng`.
  - `/usr/lib/nova-voice/`: `espeak-ng`, `libespeak-ng.so.1`,
    `libpcaudio.so.0`, `libasound.so.2`, `libstdc++.so.6`, `libgcc_s.so.1`
    (**LEGACY_DEPENDENCY** từ legacy rootfs; không có apk/minirootfs/Alpine
    repo). `/usr/share/espeak-ng-data/` bản rút gọn `vi+en`.
  - Cần dynamic musl `/lib/ld-musl-aarch64.so.1 -> /usr/lib/libc.so` và
    symlink `/usr/lib/libc.musl-aarch64.so.1 -> libc.so` (đã có khi build
    `NATIVE_MESA=1`/`NATIVE_MEDIA=1`); manifest ghi mục `offline_voice`.
- **Kiểm chứng:** `arecord`/`aplay`/`nova-audio-route voice` OK;
  `espeak-ng -v vi -a 80 -w` tạo WAV và phát OK; loopback TTS → mic →
  whisper base nhận “Xin chào, hôm nay trời đẹp bòi.”; trong app Nova AI,
  `voice say` chuyển state 3 → 0 (loa nói xong), `voice start` chuyển
  1 → 2 → gửi text vào agent. Ảnh boot đã nạp: `1d80b8f1…` (initramfs
  `01b3bf2a…`, 22.402.654 B).
