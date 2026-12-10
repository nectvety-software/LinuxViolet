# Trợ lý AI local (Assistant)

## Giới hạn dung lượng ROM và chỗ đặt model

- Boot partition của violet chỉ **64 MiB** (image ROM hiện ~48 MB). Model AI
  **không thể** nhét vào ROM image.
- Model đặt trên **userdata** (`/opt/model/`), phân vùng 58 GB - sống qua
  mọi lần flash ROM.
- Model Q2_K hiện dùng:
  `DeepSeek-V4-Pro-Qwen3.5-4B-UNCENSORED-heretic.Q2_K.gguf` (~1,96 GB) - vừa
  RAM 5,7 GB của điện thoại (khác với bản BF16 8,2 GB không chạy nổi).
- Runtime: `llama.cpp` build aarch64 static, cài trong rootfs.

## Kiến trúc

```
[Điện thoại] Assistant app (launcher)  --HTTP-->  [PC] llama.cpp server
      |                                              (model GGUF)
      +-- xác nhận hành động --> đọc/ghi file, chạy lệnh trên OS
```

- App nằm trong launcher (`SCR_ASSIST`, mở từ shortcut **Assistant**).
- Endpoint cấu hình ở `/opt/state/ai_endpoint` (mặc định
  `192.168.42.2:8080`), gọi OpenAI-style `/v1/chat/completions` (fallback
  `/completion`).
- Model trả lời có thể yêu cầu công cụ; app **chỉ thực thi sau khi người dùng
  bấm Run**:
  - `[EXEC <lệnh>]` — chạy shell, in kết quả vào hội thoại
  - `[READ <đường dẫn>]` — đọc file
  - `[WRITE <đường dẫn>]` … `[END]` — ghi file

## Chạy endpoint trên PC

Model hiện có: `D:\UAGet\model\Spark-X2.6-4B-abliterated-BF16.gguf`
(8,2 GB BF16).

- **Điện thoại không chạy được model này**: máy có 5,7 GB RAM. Cần lượng tử
  hoá (Q4_K_M ≈ 2,4 GB) mới có thể thử trên máy, và sẽ rất chậm (CPU SD675).
- **PC/WSL** có 16 GB RAM nhưng WSL mặc định 7 GB; để chạy BF16 nên tăng
  `.wslconfig` hoặc lượng tử hoá trước.

Khi đã có llama.cpp:

```powershell
# mock để test UI ngay (không cần model)
D:\Program\Python\python.exe tools\serve_ai.py --mock

# server thật
D:\Program\Python\python.exe tools\serve_ai.py --llama C:\llama\llama-server.exe --model D:\UAGet\model\Spark-X2.6-4B-abliterated-BF16.gguf
```

Lượng tử hoá (ví dụ, chạy trên PC):

```sh
./llama-quantize Spark-X2.6-4B-abliterated-BF16.gguf Spark-X2.6-4B-Q4_K_M.gguf Q4_K_M
```

## Giới hạn

- Chưa có model chạy sẵn trên máy/PC; UI + agent đã tích hợp, endpoint là phần
  cấu hình bên ngoài.
- Hành động chạy với quyền root của launcher - luôn xác nhận trước khi Run.
- Không có TLS: endpoint là HTTP trong mạng USB cục bộ.
