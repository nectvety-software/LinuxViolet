# Telephony / SIM trên violet (SM6150)

## 1. Kiến trúc

SIM không do một driver Linux đơn lẻ quản lý mà chia hai tầng:

- **SIM controller (UIM)** nằm trong **Modem Baseband (MPSS)** của Snapdragon
  675 (không phải CPU ứng dụng), nối với khay SIM qua ISO/IEC 7816
  (UIM1_DATA/CLK/RST/PRESENT + nguồn PMIC PM6150).
- **Cầu Linux ↔ Modem**: MPSS chạy firmware (`modem.mdt` + phân đoạn
  `modem.bXX`, `mba.mbn`, `qdsp6sw.mbn`, cấu hình nhà mạng `mcfg_sw.mbn`)
  được nạp bởi `qcom_q6v5_mss`; Linux nói chuyện với modem qua
  **SMEM/GLINK/QRTR** rồi giao thức **QMI**; user-space (`libqmi`/`qmicli`,
  ModemManager/oFono) xuất D-Bus cho dialer/SMS/thanh sóng.

Luồng: SIM → UIM trong MPSS → QRTR (AF_QIPCRTR) → QMI → userspace → app.

## 2. Trạng thái thực tế trên NovaLinux (đo được)

- Modem **đã boot** khi dùng Wi-Fi: `wifi-up.sh` mở `/dev/subsys_modem` (PIL
  boot) và chạy `qrtr-ns`, `rmtfs`, `tqftpserv`, `pd-mapper` từ rootfs.
- `qrtr-ns` công bố nhiều dịch vụ của modem, trong đó **UIM (svc=11) ở port 59**
  (kèm DMS svc=2, WMS svc=5 …).
- `tools/telephony/qmi_uim_probe.c` (QMI tối giản trên AF_QIPCRTR, không cần
  libqmi) đã chạy được chuỗi đầy đủ trên máy:
  1. **CTL ở port 53** (svc 0) cấp client id (giá trị `01`) bằng
     `Get Client Id (0x0022)`; port 1 trả lỗi malformed.
  2. Tra QRTR được **UIM svc=11 → node 0, port 59**.
  3. `UIM_GET_CARD_STATUS (0x002f)` trả **result=0 error=0** - modem, QRTR,
     QMI, Linux và dịch vụ UIM thông suốt.
  4. TLV card status (0x10, 35 byte):
     `00 ff ff ff ff ff ff ff ff 02 02 00 00 00 03 00 01 00 00 00 00 01 01 01 00 0b ...`
     - layout trường chưa khớp giả định ban đầu (card_state byte = 0xff),
     cần đối chiếu struct card status của libqmi để kết luận SIM present/ready.
- Định dạng wire: QRTR **không có QMUX header**, gói là 7-byte QMI service
  header (`flags, transaction, message, tlv_length`, LE) + TLV.
- Chưa có `libqmi`/`qmicli`, ModemManager, oFono, rild trong rootfs; không có
  audio stack nên thoại chưa thể có tiếng.
- Rủi ro đã biết: lỗi khi modem restart có thể reboot cả máy - init đã tắt
  tự restart modem để tránh.

## 3. Hướng hoàn thiện

1. Giải mã QMI CTL trên QRTR (đối chiếu libqmi `qmi_qrtr`), lấy client id UIM,
   đọc card status / IMSI / ICCID.
2. Đóng gói `libqmi` + `qmicli` vào rootfs (hoặc hoàn thiện probe tối giản).
3. `ModemManager` (hoặc oFono) + D-Bus cho đăng ký mạng / APN / SMS.
4. Gọi thoại cần audio stack (hiện không có soundcard) + voice service.
5. Nhánh vendor (rild + libhybris) là hướng dự phòng nếu cần dual-SIM/VoLTE
   đầy đủ.

Công cụ: `tools/telephony/qmi_uim_probe.c` (QRTR/QMI thô, build
`aarch64-linux-gnu-gcc-12 -static`).
