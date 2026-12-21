# Khảo sát UEFI port cho SM6150 / violet

Tài liệu này khảo sát những gì cần để chạy một firmware UEFI (EDK II) trên
Redmi Note 7 Pro thay cho boot image hiện tại. **Chưa có gì được build hay
chạy trên máy trong bước này.**

- Ngày: 2026-12-20.
- Kết luận nhanh: khả thi về nguyên tắc nhưng là dự án port driver nhiều
  tháng; chỉ nên làm như nhánh thử nghiệm có rollback.
- Nguồn: `docs/UEFI_BOOT_CHAIN.md`, `HARDWARE_COMPATIBILITY.md`,
  `KERNEL_DRIVER_MATRIX.md`, `DEVICE_TREE_AUDIT.md`; công khai:
  `edk2-porting/edk2-msm` (issue #411 "support for SM6150"),
  `Sasmithere/edk2-violet`, hướng dẫn port của Renegade Project.

## 1. Chuỗi boot và vị trí của UEFI

`PBL(ROM) → XBL(UEFI, Qualcomm) → ABL(UEFI app, Qualcomm) → boot image →
Linux`. XBL/ABL có chữ ký Qualcomm nên không thay được. Payload UEFI (EDK II)
sẽ được đóng gói như một boot image để ABL nạp thay kernel.

## 2. Phần cứng violet và driver DXE tương ứng

Danh sách dưới đây suy ra từ DT/kernel đang chạy của violet; cột “Nguồn driver”
ghi cái đã thấy trong các dự án edk2-msm/edk2-violet hoặc suy luận từ SoC gần.

| Phần cứng violet | Chi tiết | DXE driver cần | Nguồn driver |
|---|---|---|---|
| Flash trong | **eMMC 5.1** (`sdhci-msm`, mmcblk0), không phải UFS | SDHC/eMMC block I/O + partitions | Chưa rõ; edk2-msm dùng UFSDxe cho các máy khác → cần port SDHC |
| Màn hình | DSI nt36672a 1080×2340 | `DisplayDxe`, GDX (DSI PHY/clock) | Có driver SM8150, cần patch clock/reset |
| Cảm ứng | Novatek NVT qua I2C | `TouchDxe` | Có cho các máy khác, cần map I2C/INT |
| USB | dwc3, RNDIS/ACM | `UsbDxe`, `UsbConfigDxe`, `UsbMassStorageDxe` | Có sẵn trong edk2-msm |
| Nút nguồn/âm lượng | PM6150 GPIO | `ButtonDxe` | Có, cần sửa GPIO |
| Clock/regulator | RPMh/SPMI, PLL Fabia | `ClockDxe`, `RpmhDxe`, `SPMIDxe`, `RegulatorDxe` | Có driver SM8150, cần patch |
| IOMMU | arm-smmu | `HALIOMMUDxe`, `IommuDxe` | Có |
| IPA/GLINK/SMEM | giao tiếp với modem/DSP | `IpaDxe`, `GlinkDxe`, `SmemDxe` | Có |
| Nạp nguồn | PM6150/PM6150L | `PmicDxe`, `ChargerDxe` | Có, cần mapping |
| GPU | Adreno 612 | `KGSL/DXE` (tuỳ chọn) | Có từ SM8150 (a612 gần), thường để boot graphic console |
| Wi-Fi/BT | WCN3990 | Không bắt buộc để boot UEFI | - |
| Camera/Modem/ADSP | - | Không bắt buộc để boot UEFI | - |

Ghi chú: `edk2-violet` báo dùng ~95% driver từ SM8150, thêm
`qcsmmu850/qciommu850/qcglink7180/qcipa7180/qcgsi7180/qcpep7180/qcdxkm7180`
và patch clock (PLL Fabia không tương thích phải return sớm). Đó là bằng chứng
có người đã đi được tới desktop Windows với render phần mềm.

## 3. Chiến lược port

1. **Tái sử dụng DXE binary của Qualcomm** từ XBL violet (OTA/bootloader dump)
   cho các khối không có nguồn mở; thay DxeCore và các driver nền tảng bằng
   EDK II của edk2-msm (theo hướng dẫn Renegade: extract XBL → UEFITool →
   thay từng PE32/DEPEX vào `sm845Pkg/Binary/<codename>`).
2. **Tạo platform package** `sm6150Pkg` (dsc/fdf) từ template gần nhất
   (sm8150), đổi độ phân giải 1080×2340, đổi flash driver sang eMMC.
3. **ACPI**: viết DSDT mô tả UART/USB/PCIe/GPU/… tối thiểu cho OS; kernel 4.14
   có thể dùng ACPI nếu bật `CONFIG_ACPI` (kernel hiện tại của NovaLinux chủ
   yếu dùng DT, nên ACPI chỉ cần cho boot manager / OS khác).
4. **ESP**: phân vùng FAT nhỏ trên userdata hoặc boot chứa `/EFI/BOOT/BOOTAA64.EFI`
   + kernel/initramfs. Boot manager Rust (NovaBoot) đọc ESP, hiển thị menu,
   nạp kernel EFI-stub hoặc trả về ABL.

## 4. Build plan (chưa thực hiện)

- Dự án EDK II cần: `gcc-aarch64-linux-gnu`, Python 3, `iasl`, `nasm` (cho
  x86 host build), submodule `edk2`, `edk2-platforms`, các repo Qualcomm của
  edk2-msm.
- Build trên WSL (không cần Alpine).
- Test an toàn trước: build EDK2 cho **QEMU AAVMF** và chạy boot manager Rust
  trong máy ảo.
- Chỉ khi có ảnh UEFI boot được trong QEMU mới nghĩ tới flash thử lên máy.

## 5. Rủi ro

| Rủi ro | Mức | Giảm thiểu |
|---|---|---|
| Thay boot làm máy không boot | Cao | Backup p76/p77/p50 đã có; recovery độc lập |
| Driver DXE sai clock/reset gây treo | Cao | Test từng driver, giữ rescue shell nếu có |
| Flash controller sai (eMMC vs UFS) | Cao | Ưu tiên port SDHC trước, test trong QEMU |
| ACPI sai làm OS không nhận phần cứng | Trung bình | Giữ DT cho Linux, ACPI chỉ cho UEFI |
| Cộng đồng edk2-msm không hỗ trợ SM6150 | Trung bình | Đóng góp ngược, giữ nhánh riêng |

## 6. Cổng nghiệm thu đề xuất

1. EDK2 chạy trong QEMU AAVMF, boot manager Rust hiển thị menu. **Chưa đụng máy.**
2. EDK2 cho SM6150 build ra file `.fd`, kiểm tra offline bằng UEFITool.
3. Flash thử vào boot (có backup), boot tới UEFI shell/menu.
4. Boot được NovaLinux kernel từ ESP.
5. Rollback bằng recovery.

Hiện mới đạt mức 0 (tài liệu). Bước kế tiếp an toàn là (1).
