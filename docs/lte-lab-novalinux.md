# Phòng lab LTE tự dựng cho violet (mô hình ChipCell)

Tài liệu này mô tả phần cứng cần mua và phần NovaLinux phải làm để một chiếc
Redmi Note 7 Pro chạy NovaLinux có thể đăng ký vào một trạm LTE tự dựng trong
buồng chắn sóng, dùng test USIM — cùng ý tưởng với dự án ChipCell
(<https://github.com/whstudio123/ChipCell>), nhưng ghi lại theo góc nhìn của
máy chạy NovaLinux.

> **Cảnh báo pháp lý và an toàn.** Phát LTE cần giấy phép tần số; vỏ chắn sóng
> không thay thế giấy phép. Chỉ vận hành trong buồng chắn sóng đã đóng kín,
> cách xa thiết bị khác, và không kết nối anten ra ngoài. Bo mạch có thể phát
> ngay khi cấp nguồn hoặc reset, kể cả khi chưa có thuê bao thử.

## 1. Danh sách linh kiện

| # | Linh kiện | Thông số cần đúng | Vai trò |
|---|---|---|---|
| 1 | Board **ESP32-S31 N16R16** | 16 MB flash, 16 MB PSRAM, đúng biến thể "S31" (có phần RF LTE) | Chạy firmware ChipCell: định thời radio, baseband, xác thực thuê bao, gateway IP |
| 2 | **Test USIM** (thẻ SIM thử) | Cùng cặp K/OPc với firmware; IMSI thuộc dải test | Thuê bao để trạm xác thực |
| 3 | Đầu đọc/ghi USIM (PC/SC reader + phần mềm) | Hỗ trợ ghi K/OPc, IMSI, ADM | Nạp/nhân bản test USIM |
| 4 | **Buồng chắn sóng** (RF shielded enclosure) | Suy hao ≥ 80 dB ở 2.5 GHz, có cửa và gioăng | Cách ly máy và board với mạng thật |
| 5 | Nguồn cách ly + lọc nguồn | USB có lọc ferrite, nguồn tuyến tính | Tránh rò RF ra ngoài qua cáp |
| 6 | Bộ lọc/attenuator + coupler cho đường tham chiếu | Dải B41 (2500 MHz), công suất phù hợp | Ghép tín hiệu tham chiếu vào đường thu mà không lọt ra đường phát |
| 7 | **Nguồn tham chiếu LTE TDD chuẩn (normal CP)** | 2330.0 MHz hoặc 2624.6 MHz, MIB giải mã được, cách ly với đường phát | ChipCell cần một tham chiếu downlink hợp lệ để hiệu chỉnh |
| 8 | Anten trong buồng (2×) | B41, gắn cố định, khoảng cách ngắn | Một cho board, một cho máy |
| 9 | Điện thoại test | Hỗ trợ **Band 41**, cài được APN | Thiết bị đăng ký (chính là violet) |
| 10 | (tuỳ chọn) USB-Ethernet cách ly quang | – | Lấy dữ liệu log ra ngoài mà không phá chắn sóng |

Ghi chú từ tài liệu ChipCell: firmware cấp APN **`babylte`** và địa chỉ IPv4
**`172.16.0.2`** cho máy khi bearer dữ liệu được kích hoạt; máy có thể phải khai
báo APN thủ công nếu profile mặc định không dùng được.

## 2. Phần tích hợp phía NovaLinux (violet)

Máy chỉ cần đăng ký mạng, nhận IP và mở trang nội bộ; không cần phần mềm đặc
biệt của ChipCell. Các việc dưới đây dùng đúng lớp telephony vừa dựng
(`drv-os::modem`, QMI qua QRTR):

1. **Chọn mạng thủ công**: `NAS` — duyệt danh sách PLMN và chọn PLMN của trạm
   thử (`NAS_SCAN` 0x0021, `NAS_INITIATE_NETWORK_REGISTER` 0x0022) thay vì
   automatic, để máy không bám mạng thật.
2. **Khai báo APN**: thêm profile `babylte` (IPv4, type `default`) qua
   `WDS_CREATE_PROFILE` / `WDS_MODIFY_PROFILE` trước khi
   `WDS_START_NETWORK_INTERFACE`, rồi cấu hình địa chỉ nhận được vào
   `nova-netd`.
3. **Hiển thị trạng thái**: `modem nas` đã đọc được `registration`, `cs`, `ps`,
   `radio_ifaces` — dùng số liệu này cho màn hình trạng thái mạng trong
   launcher (thay vì "searching" như khi không có SIM).
4. **SMS qua mạng thử**: khi đã đăng ký, `WMS` hoạt động bình thường; bảng
   message id đời mới đã dò được (xem commit `af3d772`), chỉ cần chốt id
   `RAW_SEND` để gửi/nhận tin trong lab.
5. **Kiểm tra sau khi nối**: `nova-drives modem services` phải thấy
   WDS/DMS/NAS/WMS; `modem dms` trả IMEI; `modem nas` trả
   `registration=registered-home` (thay vì `searching`).

## 3. Trạng thái phần NovaLinux đã sẵn sàng

- QRTR + QMI transport chạy thật trên violet (kernel #9), đã đọc được IMEI
  `865326047621035`, MEID `99001370382103`.
- `nova-drives modem services|dms|nas|qmi` là công cụ chẩn đoán cho lab.
- Việc còn lại là các lệnh NAS/WDS nêu trên (đăng ký mạng thủ công + APN),
  không cần driver mới.
