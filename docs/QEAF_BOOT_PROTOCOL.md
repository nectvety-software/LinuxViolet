# Giao thức boot QEAF Os (SM6150 / violet)

## Biên giới Secure Boot trên máy retail

Chuỗi khởi động của Snapdragon 675 (SM6150):

```
PBL (ROM) → XBL (ký) → ABL (ký, chứa fastboot stock) → QEAF bootloader / UEFI → kernel-qeaf
```

eFuse Secure Boot của máy retail **xác minh chữ ký XBL và ABL** kể cả khi Android
bootloader đang unlock. Vì vậy **không thay thế `xbl` hay `abl` bằng code chưa ký**
(rủi ro hard-brick). Đường đi an toàn:

- **UEFI QEAF**: PE32+ AArch64 application (`out/qeaf-bootloader/qeaf-uefi.efi`),
  chainload từ môi trường UEFI hiện có (không ghi đè `abl`).
- **Stage-2 bootloader QEAF**: Android boot image (`out/boot-qeaf-stage2.img`)
  nạp qua ABL như kernel, sau đó tự bàn giao sang `kernel-qeaf`.
- **Fastboot QEAF**: chạy như logic trong bootloader/UEFI/kernel, **không** ghi đè
  fastboot của `abl`.

## ABI bàn giao `x0` / `x1`

| Thanh ghi | Nội dung |
|---|---|
| `x0` | Địa chỉ vật lý DTB (FDT v17) |
| `x1` | Địa chỉ vật lý `BootInfo*` |

`BootInfo` định nghĩa tại `boot/crates/qeaf-boot-protocol/src/lib.rs`:

- `BOOT_INFO_MAGIC = 0x5145_4146` (`"QEAF"`), `BOOT_INFO_VERSION = 1`.
- `BootInfo::validate()` kiểm magic/version/size trước khi dùng.
- Trường: kernel/DTB/initrd/cpio ranges, RAM base/size, `FramebufferInfo`,
  cmdline, tên bootloader, flags, boot reason.
- Flags: `BOOT_FLAG_HAS_FRAMEBUFFER`, `BOOT_FLAG_HAS_INITRD`,
  `BOOT_FLAG_FROM_UEFI`, `BOOT_FLAG_FROM_STAGE2`, `BOOT_FLAG_ENTER_FASTBOOT`.
- Boot reasons: `BOOT_REASON_COLD`, `BOOT_REASON_FASTBOOT`,
  `BOOT_REASON_RECOVERY`, `BOOT_REASON_UEFI`.
- Pixel format GOP: `FB_FORMAT_UEFI_RGBX8888 = 3`, `FB_FORMAT_UEFI_BGRX8888 = 4`.

## Luồng stage-2 (`boot/bootloader/src/main.rs`)

1. ABL nạp `Image.gz` của stage-2 bootloader; `_start` giữ `x0` DTB và `x1` BootInfo,
   zero BSS, đặt stack 128 KiB.
2. Parse FDT bằng `qeaf-fdt`, vá `/memory` nếu cần, lấy `/chosen linux,initrd-*`.
3. Giải nén `newc` cpio bằng `qeaf-cpio`, kiểm `MANIFEST.SHA256` bằng
   `qeaf-sha256` (FIPS 180-4 không dependency), kiểm header `ARM\x64`.
4. Chép kernel vào vùng RAM an toàn, dọn D-cache, dựng `BootInfo`, nhảy sang
   kernel (`msr daifset, #0xf`, tắt MMU/C/I, `tlbi vmalle1`, `br x3`).

## Luồng UEFI (`boot/uefi/src/main.rs`)

1. `efi_main(image_handle, st)` in qua ConOut, nạp `\EFI\QEAF\kernel.bin`.
2. Kiểm `\EFI\QEAF\MANIFEST.SHA256` nếu có; nạp tuỳ chọn `bootargs.txt`,
   `initramfs.cpio`, `violet.dtb` hoặc dùng `EFI_DTB_TABLE_GUID`.
3. Đọc memory map, vá `/memory`, `AllocatePages`, dựng `BootInfo` từ GOP.
4. Gọi `ExitBootServices` (retry khi `EFI_INVALID_PARAMETER`) rồi nhảy kernel.

## Build ngoại tuyến / kiểm chứng

```sh
bash boot/build.sh                         # bootloader + UEFI + manifest
bash boot/pack_qeaf_boot.py --kernel out/kernel-qeaf/kernel-qeaf.bin
bash kernel-qeaf/build.sh                  # Image.gz + Image.gz.qeaf-manifest
bash build/build_native_boot.sh            # out/boot-qeaf.img, bắt buộc qeaf_kernel=1
```

`build/build_native_boot.sh` **từ chối** kernel Linux nếu thiếu manifest
`qeaf_kernel=1` + `gz_sha256` khớp. `tools/auto.ps1 -Flash` đã bị vô hiệu hoá
(`throw`) để không còn đường flash Linux tự động.

**Chưa flash bất kỳ ảnh nào.** Mọi ảnh trong `out/` chỉ được build và xác minh
offline. Xem [QEAF_BAREMETAL_ROADMAP.md](QEAF_BAREMETAL_ROADMAP.md) cho trạng
thái từng driver và các bước còn thiếu.
