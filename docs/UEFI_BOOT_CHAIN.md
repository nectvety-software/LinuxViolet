# UEFI trên NovaLinux / Redmi Note 7 Pro (violet)

## 1. Chuỗi khởi động hiện tại (thực tế trên máy)

```
PBL  (ROM, Qualcomm, không thể thay)
 └─ XBL  (UEFI firmware của Qualcomm, có chữ ký)
     └─ ABL  (UEFI application: fastboot / recovery / boot, có chữ ký)
         └─ boot image (Android header v2)
             └─ Linux kernel 4.14 + initramfs (Alpine hoặc Nova Native)
```

Điểm quan trọng: **thiết bị đã có UEFI firmware nằm giữa phần cứng và hệ điều
hành** - đó là XBL/ABL do Qualcomm cung cấp. NovaLinux hiện nối vào ở tầng
"OS payload" (boot image), không thay firmware.

## 2. Có thể thay gì?

| Tầng | Thay được? | Lý do |
|---|---|---|
| PBL (ROM) | Không | Nằm trong mask ROM |
| XBL | Không (thực tế) | Qualcomm ký; secure boot |
| ABL | Không (thực tế) | Qualcomm ký; fastboot/boot nằm ở đây |
| boot image (kernel + initramfs) | **Có** | Đây là chỗ NovaLinux đang dùng |
| recovery image | **Có** | Dùng cho rollback/flash |
| userdata | Có (nhưng phải backup) | `/opt` |

Vì vậy "viết UEFI firmware mới" cho violet không phải là thay XBL/ABL, mà là
tạo một **payload UEFI thay thế boot image** để ABL nạp nó như một "kernel".

## 3. Đường khả thi: EDK2 (UEFI) trong phân vùng boot

Cộng đồng đã và đang port EDK2 cho các máy Snapdragon qua dự án
`edk2-porting/edk2-msm` (Renegade Project). Với violet:

- Issue mở: `edk2-porting/edk2-msm#411` "support for SM6150" (Xiaomi).
- Repo thử nghiệm: `Sasmithere/edk2-violet` - dùng driver từ SM8150, mục tiêu
  chạy Windows 11; đã có báo cáo lên tới desktop nhưng render phần mềm, GPU
  và touch còn chậm.
- Diễn đàn Renegade có chủ đề port cho Note 7 Pro bị kẹt ở màn hình nạp
  driver (`DisplayDxe`, `ButtonDxe`, `ClockDxe`, `HALIOMMUDxe`, `UFSDxe`...).

Các mảnh cần có để một UEFI port chạy được trên violet:

1. **DXE drivers** cho SM6150: clock/regulator, UFS, USB (dwc3), display (DSI
   nt36672a), button, IOMMU, SMEM/GLINK, IPA...
2. **ACPI** (hoặc device tree) mô tả phần cứng cho OS.
3. **ESP** (FAT) trên userdata/boot chứa kernel + initramfs + boot manager.
4. **Boot manager** kiểu LinuxBoot / Rust UEFI app để nạp NovaLinux.
5. **Rollback**: boot/recovery backup đã có.

## 4. Đánh giá cho NovaLinux

- Lợi ích: chuẩn hoá boot (ESP, nhiều OS, menu, không phụ thuộc Android boot
  header), có thể boot kernel EFI-stub hoặc chainload.
- Rủi ro: thay boot image bằng firmware UEFI là thay đổi lớn; nếu driver DXE
  sai có thể không boot được (rollback bằng recovery). Công sức driver là
  hàng tuần-hàng tháng và phụ thuộc code của cộng đồng, không phải kernel
  driver hiện có.
- Hiện trạng NovaLinux: boot image hiện tại đã chạy tốt cả bản Alpine và bản
  Nova Native; **chưa có nhu cầu bắt buộc** phải có UEFI để hoạt động.

## 5. Đề xuất lộ trình

1. **Nghiên cứu (an toàn)**: dựng `edk2-msm` cho QEMU (AAVMF) trên PC, viết
   boot manager Rust ("NovaBoot") chạy dưới UEFI, test hoàn toàn trên host.
2. **Khảo sát SM6150**: đối chiếu driver đã có cho các SoC gần (SM8150) và DT
   violet; ghi danh sách thiếu vào tài liệu này.
3. **Thử trên máy (chỉ khi có xác nhận)**: build payload UEFI, flash vào boot
   qua recovery, giữ backup rollback.
4. Không thay XBL/ABL, không đụng phân vùng khác.

## 6. Giới hạn

- Không thể thay UEFI firmware gốc (XBL/ABL) trên máy này.
- UEFI port cho SM6150 hiện là thử nghiệm của cộng đồng, chưa có trong repo
  này; tài liệu này chỉ ghi nhận đường đi và trạng thái.
