# HTTP server phục vụ ảnh và store

Điện thoại chỉ nói chuyện với PC qua link USB RNDIS (điện thoại
`192.168.42.1`, PC `192.168.42.2`). Mọi thứ cần tải vào máy — ảnh boot,
ảnh recovery, gói ứng dụng — đều lấy từ một HTTP server tĩnh trên PC, cổng
**8000**, phục vụ thư mục `out/`.

Công cụ chuẩn của dự án: [`tools/serve.py`](../tools/serve.py) (Python
stdlib, không phụ thuộc gói ngoài). Prompt ngắn để giao việc cho agent:
[http-server-prompt.md](http-server-prompt.md).

## 1. Chạy server

```sh
# Windows (Python đã cài paramiko cũng dùng được cho việc này)
D:/Program/Python/python.exe D:/os-system/LinuxViolet/tools/serve.py

# WSL / Linux
python3 /mnt/d/os-system/LinuxViolet/tools/serve.py
```

Tuỳ chọn:

| Cờ | Mặc định | Ý nghĩa |
|---|---|---|
| `--dir` | `<repo>/out` | thư mục phục vụ |
| `--bind` | `0.0.0.0` | địa chỉ lắng nghe |
| `--port` | `8000` | cổng TCP |

Khi khởi động server in ra các địa chỉ LAN và địa chỉ RNDIS
(`http://192.168.42.2:8000/`), sau đó log từng request kèm IP client. Dừng
bằng `Ctrl+C`.

Đặc điểm:

- Threaded (`ThreadingHTTPServer`) nên tải ảnh 32 MB và store cùng lúc không
  chặn nhau.
- Gửi header `Cache-Control: no-store` để điện thoại luôn lấy ảnh mới sau
  khi build lại.
- Ép MIME cho `.img`, `.qeapp`, `.vqea`, `.qen`, `.rgba`, `.txt`, `.json`.
- Bỏ qua traceback khi client đóng sớm (busybox `wget --spider`, huỷ tải).

## 2. Đường dẫn điện thoại dùng

| URL | Dùng bởi |
|---|---|
| `http://192.168.42.2:8000/boot-novalinux.img` | `/etc/recovery.conf` (`NOVA_BOOT_URL`), `flash-novalinux` |
| `http://192.168.42.2:8000/recovery-novalinux.img` | `NOVA_REC_URL` (nếu có) |
| `http://192.168.42.2:8000/apps/index.txt` | launcher: danh sách store (`id\|name\|file\|sha\|size`) |
| `http://192.168.42.2:8000/apps/<file>` | launcher: tải gói `.tgz` / `.qeapp` / `.vqea` |

Launcher đọc `STORE_BASE` từ `/etc/nova-ui.conf`
(mặc định `http://192.168.42.2:8000/apps`). Recovery đọc URL + SHA từ
`/etc/recovery.conf`; SHA của boot được nhúng lúc build recovery nên sau khi
đổi boot image phải build lại recovery nếu muốn dùng
`flash-novalinux` không kèm hash.

## 3. Kiểm tra

Trên PC:

```sh
curl -s -I http://127.0.0.1:8000/boot-novalinux.img
# HTTP/1.0 200 OK
```

Trên điện thoại (qua SSH):

```sh
wget -q -O /tmp/idx http://192.168.42.2:8000/apps/index.txt && cat /tmp/idx
wget -q -O /tmp/img http://192.168.42.2:8000/boot-novalinux.img
sha256sum /tmp/img        # khớp sha của out/boot-novalinux.img
```

Log server phải hiện dòng `GET ... 200` với IP `192.168.42.1`.

## 4. Lỗi thường gặp

| Triệu chứng | Nguyên nhân / xử lý |
|---|---|
| `serve: cannot listen on 0.0.0.0:8000` | cổng đang bị chiếm — dừng server cũ (`netstat -ano \| findstr :8000` trên Windows) hoặc đổi `--port` (nhớ sửa URL trong `/etc/nova-ui.conf` / recovery) |
| Điện thoại `wget` báo `Connection refused` | server chưa chạy hoặc Windows Firewall chặn; cho phép Python trên mạng Private |
| `Connection timed out` | sai IP PC: kiểm tra `ipconfig` adapter RNDIS phải là `192.168.42.2` |
| Tải xong nhưng SHA sai | file trong `out/` chưa được cập nhật từ `/root/build/out` (WSL) — copy lại ảnh mới rồi thử lại |
| Log có traceback `ConnectionAbortedError` | client đóng sớm; bản mới đã bỏ qua, nếu vẫn thấy thì client đang huỷ giữa chừng |

## 5. Prompt mẫu (dùng lại với agent)

Bật server (chạy nền, kiểm tra hai chiều):

```
Bật HTTP server NovaLinux phục vụ D:/os-system/LinuxViolet/out trên cổng 8000
bằng D:/Program/Python/python.exe D:/os-system/LinuxViolet/tools/serve.py.
Chạy nền, sau đó kiểm tra:
- PC: curl -I http://127.0.0.1:8000/boot-novalinux.img trả 200
- Điện thoại: ssh root@192.168.42.1 wget http://192.168.42.2:8000/apps/index.txt
Báo log server và cách dừng (PID/task).
```

Kiểm tra và sửa khi store không tải được:

```
Store trên điện thoại không tải được index. Kiểm tra theo thứ tự:
1. Server cổng 8000 có chạy không (curl 127.0.0.1:8000/apps/index.txt).
2. Adapter RNDIS trên PC có đúng 192.168.42.2 không (ipconfig).
3. Từ điện thoại wget http://192.168.42.2:8000/apps/index.txt xem lỗi gì.
4. Nếu do firewall/port, đổi cổng và cập nhật STORE_BASE trong /etc/nova-ui.conf.
Chỉ đọc/sửa cấu hình, không flash phân vùng nào.
```

Nạp ROM qua server (sau khi đã có server + ảnh mới):

```
Nạp boot image mới qua recovery:
1. Copy /root/build/out/boot-novalinux.img (WSL) sang out/ trên Windows,
   lấy sha256.
2. Chạy tools/serve.py trên cổng 8000.
3. Trong recovery: flash-novalinux <sha256> -y, xác nhận dòng VERIFIED.
4. reboot -f, chờ SSH trở lại, xác nhận hostname violet-linux và
   sha256 /usr/bin/nova-launcher khớp rootfs đã build.
Không ghi userdata; báo lại bằng chứng đo được.
```

Dừng server:

```
Dừng HTTP server NovaLinux đang chạy nền trên cổng 8000 (task/process đã bật
bằng tools/serve.py) và xác nhận cổng đã đóng.
```
