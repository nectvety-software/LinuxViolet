# Prompt: clipboard & selection của Nova OS (dùng chung, không tự viết lại)

**Bắt buộc khi** thêm/sửa bất kỳ ô nhập văn bản, menu Copy/Cut/Paste, hay tính
năng "dán" trong app NovaLinux — kể cả app C native lẫn app QEAF/.qeapp.

## Quy tắc

1. **Không tự cài đặt copy/paste.** OS đã có sẵn trong ảnh: `nova-clipboard`
   (contract v2, `clipboard.d`), `nova-copypaste` (chọn từ/đoạn Unicode +
   toolbar nổi), `nova-selection` (engine Rust của trình duyệt, cùng engine
   Firefox-style dùng cho trang web), `nova-clip-history` (bảng nhớ tạm) và
   `nova-clip-os` (keo dán 4 dòng cho app). Không viết buffer/marker/format
   riêng, không tự quản lý file clipboard riêng.
2. **Một app mới chỉ thêm 4 lời gọi** (`tools/ui-kit/nova-clip-os.h`):

   ```c
   #include "nova-clip-os.h"
   static struct nv_clip_os cos;

   // mỗi vòng lặp, trước khi xử lý input:
   int act = nv_clip_os_tick(&cos);
   if (act) { app_cp_apply(act); redraw(); }

   // đầu tap handler:
   if (nv_clip_os_tap(&cos, x, y)) { redraw(); return; }

   // trong long-press handler:
   if (nv_clip_os_long(&cos, &cp_tb, x, y, W(), H())) { redraw(); return; }

   // cuối draw(), sau mọi thứ khác:
   nv_clip_os_draw(&cos, 2);
   ```

   `app_cp_apply()` chỉ cần dispatch 4 action `NV_CP_ACTION_COPY/CUT/PASTE/
   SELECT_ALL` sang `nv_cp_apply()` (hoặc các hàm `nv_cp_*` tương ứng).
3. **Link đúng archive** — app C static phải dùng bản glibc aarch64:
   `libnova-clipboard.a`, `libnova-copypaste.a`, `libnova-clip-history.a`,
   `libnova-clip-os.a` và `libnova_selection.a`
   (`tools/selection-rs/target/aarch64-unknown-linux-gnu/release/`), build với
   `-DNOVA_SEL_STATIC -I tools/ui-kit -I tools/selection-rs/include`. Script
   mẫu: `build/build_native_clip_apps.sh`.
4. **Đừng đổi contract.** `clipboard.d/index` vẫn đúng 3 trường
   `<seq>\t<kind>\t<label>`; chế độ CẮT nằm ở marker rỗng `<seq>.cut`. Reader
   cũ phải đọc được (coi mọi mục là copy).
5. **Kích hoạt toàn OS** đi qua kênh yêu cầu `clipboard.d/cmd`
   (`nv_clip_request`/`nv_clip_take_request`, một lần, hết hạn 5 giây). App chỉ
   cần gọi `nv_clip_os_tick()` là nhận được Ctrl+C/X/V từ shell, bàn phím ảo,
   sheet lịch sử hay CLI `nova-clip`.
6. **App QEAF/.qeapp**: dùng ops clipboard của ABI (xem `tools/qeaf`,
   `docs/qeaf.md`); không mở `/opt/state/clipboard*` trực tiếp.

## Kiểm thử trước khi báo xong

```sh
bash tools/ui-kit/test-sel-host.sh      # engine + fallback
bash tools/ui-kit/test-cliph-host.sh    # bảng lịch sử
bash tools/ui-kit/test-clipos-host.sh   # keo dán 4 dòng
bash tools/clipctl/test-clipctl-host.sh # kênh yêu cầu + CLI
bash tools/files/test-paste-host.sh     # dán trong NovaFiles
```

Trên máy: `nova-clip add-text "x"`, `nova-clip list`, `nova-clip pick 0
--paste`, `nova-clip take` (kỳ vọng `3`), rồi thử tay: giữ nút **Dán** để mở
bảng nhớ tạm.

## Cạm bẫy đã gặp

- Header trong `/root/build/vqe-osui/include` là **bản copy**: sau khi sửa
  `tools/ui-kit/*.h` phải `cp -f tools/ui-kit/*.h /root/build/vqe-osui/include/`
  nếu không app build theo `VQE_UI_INC` sẽ thiếu enum mới.
- `tools/files/main.c` và `tools/nova-ai/main.c` là **CRLF** — mọi patch phải
  đọc/ghi nhị phân và giữ CRLF.
- Không dùng `ar r` lên `.a` cũ (gây `multiple definition`): xoá rồi tạo lại.
- Script stage app của ảnh lấy từ `NATIVE_LEGACY_ROOTFS` (mặc định
  `/root/build/rootfs`): build xong phải `install` vào đó, rồi **giải nén ảnh
  ra kiểm lại kích thước/chuỗi** trước khi nạp máy.
