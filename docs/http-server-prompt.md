# Prompt spec HTTP server

Prompt ngắn để giao việc bật/kiểm tra HTTP server phục vụ ảnh và store cho
AI/agent. Chi tiết đầy đủ nằm trong [http-server.md](http-server.md); file
này chỉ giữ các ràng buộc bắt buộc.

---

Bạn đang vận hành NovaLinux trên Redmi Note 7 Pro. PC và điện thoại nối bằng
USB RNDIS: điện thoại `192.168.42.1`, PC `192.168.42.2`. Mọi file đưa vào máy
(ảnh boot/recovery, gói app) đều tải qua HTTP server tĩnh trên PC, cổng
**8000**, phục vụ thư mục `out/` của repo `LinuxViolet`.

## Công cụ

- `tools/serve.py` — server chuẩn (Python stdlib, threaded). Không viết lại
  bằng framework ngoài, không cần cài thêm gói.
- Chạy:

```sh
D:/Program/Python/python.exe D:/os-system/LinuxViolet/tools/serve.py
# hoặc WSL: python3 /mnt/d/os-system/LinuxViolet/tools/serve.py
```

- Cờ: `--dir` (mặc định `<repo>/out`), `--bind` (`0.0.0.0`), `--port` (`8000`).

## Ràng buộc

- Bind `0.0.0.0` để điện thoại truy cập được qua RNDIS; log từng request kèm
  IP client.
- Gửi `Cache-Control: no-store` (ảnh build lại phải tải được bản mới).
- Ép MIME `.img`, `.qeapp`, `.vqea`, `.qen`, `.rgba`, `.txt`, `.json`.
- Bỏ qua traceback khi client đóng sớm (busybox `wget --spider`, huỷ tải).
- **Không** flash/ghi phân vùng khi chỉ được yêu cầu bật server; mọi thao tác
  ghi `boot`/`recovery` cần xác nhận riêng và kèm SHA-256.
- Không sửa URL/hash trong `/etc/recovery.conf` trừ khi được yêu cầu; hash
  boot được nhúng lúc build recovery.

## Tích hợp sẵn có

| Thành phần | URL |
|---|---|
| `flash-novalinux` / `NOVA_BOOT_URL` | `http://192.168.42.2:8000/boot-novalinux.img` |
| `NOVA_REC_URL` | `http://192.168.42.2:8000/recovery-novalinux.img` |
| Launcher (`STORE_BASE`) | `http://192.168.42.2:8000/apps` → `index.txt`, gói |

`STORE_BASE` đọc từ `/etc/nova-ui.conf`; `index.txt` mỗi dòng
`id|name|file|sha256|size`.

## Kiểm chứng bắt buộc

1. PC: `curl -s -I http://127.0.0.1:8000/boot-novalinux.img` → `200 OK`.
2. Điện thoại:
   `wget -q -O /tmp/idx http://192.168.42.2:8000/apps/index.txt && cat /tmp/idx`
   → thấy dòng `id|name|...`.
3. Log server có `GET ... 200` với client `192.168.42.1`.
4. Khi dừng bằng Ctrl+C phải in `serve: stopped`; cổng 8000 được nhả.

## Định nghĩa hoàn thành

- Server chạy (nền hoặc foreground), hai kiểm chứng trên đều đạt.
- Báo lại: thư mục phục vụ, cổng, URL RNDIS, log mẫu, cách dừng (PID/task).
- Nếu có nạp ROM kèm theo: nêu rõ sha256 ảnh, dòng `VERIFIED`, và bằng chứng
  máy chạy `violet-linux` sau reboot — chỉ khi người dùng đã cho phép ghi
  phân vùng.
