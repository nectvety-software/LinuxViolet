# `usb-rea` trong QEAF Os (phân tích USB, không phải driver SoC)

Nguồn: <https://github.com/emirmrkaljevic/usb-rea> (MIT, `usb-rea==0.7.28`).
Cài đặt trong môi trường WSL tách biệt (không đưa vào repo):

```sh
uv venv /tmp/usb-rea-venv   # nếu ensurepip thiếu: uv pip install --python /tmp/usb-rea-venv/bin/python usb-rea
/tmp/usb-rea-venv/bin/python -m usb_rea demo --device fan
```

Kết quả demo đã chạy và dời ra `out/usb-rea/demo/` (gitignored):
`report.md`, `fan_driver.py`, `fan.lua`, `fan.pcap`, `fan.pcap.actions.json`, `__init__.py`.

## Phạm vi sử dụng hợp lệ cho QEAF

`usb-rea` là công cụ **suy luận giao thức từ bản capture USB** (Python + pyusb),
sinh báo cáo, scaffold driver pyusb, dissector Wireshark và decode HID. Với QEAF nó hữu ích ở:

1. **Đối chiếu gói fastboot over USB**: capture luồng `fastboot getvar`, `download:`,
   `flash`, `boot`, xác nhận header 64 byte (`DATA...`, `OKAY`, `FAIL`, `INFO`),
   chunk size 64 KiB, endpoint/bulk transfer và thứ tự trả lời của
   `boot/crates/qeaf-fastboot/src/lib.rs`.
2. **Phân tích EDL / diagnostic / HID** khi cầm tay không có nguồn schematic:
   tạo `report.md` + `*.lua` để soi trên Wireshark trước khi viết state machine Rust.
3. **Kiểm chứng giao thức gadget sau khi bật DWC3 DMA**: đối chiếu
   SETUP/IN/OUT, descriptor, string, alt-setting với cấu hình DWC3 device mode.

Ví dụ quy trình khi có capture thật:

```sh
usb-rea analyze --input capture.pcap --output out/usb-rea/capture-report
usb-rea report  --input capture.pcap --output out/usb-rea/report.md
```

## Giới hạn cần nói rõ

- `usb-rea` **không** đọc MMIO/SPMI/QMI, **không** port được driver Qualcomm
  (GCC, QUSB2 PHY, DWC3, SPMI PMIC Arbiter, UFS, WCN3990) sang kernel Rust.
- `usb-rea` **không** viết UEFI, bootloader hay fastboot firmware; nó chỉ là
  công cụ phân tích/đối chiếu giao thức.
- Không có capture USB thật từ máy `violet` trong phiên này → chưa có kết quả
  `usb-rea` nào cho fastboot QEAF; chỉ mới xác nhận công cụ chạy được với demo.

## Điểm nối dự kiến trong QEAF

| Thành phần QEAF | Vai trò | Điểm nối `usb-rea` |
|---|---|---|
| `boot/crates/qeaf-fastboot` | State machine fastboot không cấp phát | So sánh `OKAY`/`FAIL`/`DATA` với capture |
| `kernel-qeaf/src/usb.rs` | GCC/GDSC/QUSB2/DWC3 device-mode init | Đối chiếu descriptor/endpoint sau khi bật DMA |
| `kernel-qeaf/src/trb.rs` | DWC3 TRB ring | Đối chiếu URB/transfer trên Wireshark |
| `kernel-qeaf/src/bt_fw.rs` | WCN3990 H4 TLV (UART, không phải USB) | Không áp dụng; dùng logic TLV nội bộ |

Xem thêm [QEAF_BAREMETAL_ROADMAP.md](QEAF_BAREMETAL_ROADMAP.md) để biết trạng thái
triển khai thật của từng mục.
