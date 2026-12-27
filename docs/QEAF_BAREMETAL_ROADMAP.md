# QEAF Os bare-metal — trạng thái thật và lộ trình

Mục tiêu gốc: **hệ điều hành Rust thuần không dùng nhân Linux** trên Redmi Note 7 Pro
(`violet`, SM6150), giữ nguyên UI, viết lại UEFI/bootloader/fastboot, port driver
Qualcomm. Tài liệu này phân biệt rõ **đã kiểm chứng trên thiết bị**, **đã build/test
offline** và **chưa chạy trên phần cứng**.

## 1. Nhãn trạng thái

| Nhãn | Ý nghĩa |
|---|---|
| `VERIFIED (device)` | Đo/chạy thật trên máy trước khi bỏ Linux; bằng chứng trong `CHANGELOG/` |
| `BUILD+TEST OK` | Biên dịch chéo AArch64 + unit test host pass; **chưa flash** |
| `IMPLEMENTED / UNTESTED` | Có mã nguồn nhưng chưa chạy trên phần cứng bare-metal |
| `NOT IMPLEMENTED` | Chưa có; không được tuyên bố là hoạt động |

## 2. Bảng thành phần

| Thành phần | Trạng thái | Ghi chú |
|---|---|---|
| Loại bỏ tàn dư Linux khỏi đường build | `BUILD+TEST OK` | Xoá `build/build_kernel.sh`, `build/build_boot.sh`, `kernel/novalinux.config`, `kernel/qca-bt-init-speed.patch`, fallback Linux `kernel-Image.gz`; `tools/auto.ps1 -Flash` `throw` |
| UI (`tools/shell`, `tools/ui-kit`) | `VERIFIED (device)` | Giữ nguyên, `git diff --stat tools/shell tools/ui-kit` rỗng |
| `boot/crates/qeaf-sha256` | `BUILD+TEST OK` | SHA-256 không dependency, vector FIPS + incremental |
| `boot/crates/qeaf-boot-protocol` | `BUILD+TEST OK` | ABI `BootInfo` v1, `x0` DTB / `x1` BootInfo |
| `boot/crates/qeaf-cpio` | `BUILD+TEST OK` | `newc` parser, align 4, `TRAILER!!!` |
| `boot/crates/qeaf-fdt` | `BUILD+TEST OK` | FDT v17, parse thật OTA DTB 2661 node / 13143 property |
| `boot/crates/qeaf-sparse` | `BUILD+TEST OK` | Android sparse v1 (RAW/FILL/DONT_CARE/CRC32) |
| `boot/crates/qeaf-fastboot` | `BUILD+TEST OK` | State machine không cấp phát; `flash` **từ chối** nếu không có backend |
| `boot/bootloader` (stage-2 ARM64) | `BUILD+TEST OK` | Cpio + manifest + `ARM\x64` + cache clean + jump |
| `boot/uefi` (PE32+ AArch64) | `BUILD+TEST OK` | ConOut, GOP, LoadedImage, DTB, ExitBootServices, jump |
| `kernel-qeaf` entry / BSS / exceptions | `IMPLEMENTED / UNTESTED` | `src/main.rs`, `src/arch.rs`, `linker.ld` |
| MMU 4 GiB identity map | `IMPLEMENTED / UNTESTED` | `src/mmu.rs`, `src/paging.rs`; Device-nGnRE / Normal WB / Normal NC |
| GICv3 + polled arch timer | `IMPLEMENTED / UNTESTED` | `src/gicv3.rs`, `CNTPCT_EL0` (chọn poll để tránh hazard ngắt lúc bring-up) |
| Framebuffer console / dashboard | `IMPLEMENTED / UNTESTED` | `src/console.rs`, `src/font.rs`; ABL splash `0x9c000000` 1080×2340 fallback |
| Persistent log ring | `IMPLEMENTED / UNTESTED` | `src/ringlog.rs` trong `ramoops` `0xa1600000 + 0x400000` |
| SPMI PMIC Arbiter v5 | `VERIFIED (device)` | `src/spmi_fmt.rs`, `src/pmic_reboot.rs`; APID 0x8d PON pm6150; ghi `SOFT_RB_SPARE=0x02`, `PS_HOLD_RST_CTL` bit0=1 (warm reset) → tự về recovery (`p77`) kèm SSH sau ~35 s (đã chứng minh nhiều lần) |
| USB3 primary + QUSB2 PHY + DWC3 ID | `IMPLEMENTED / UNTESTED` | `src/usb.rs`; GCC/GDSC/RCG2/QUSB2 init, đọc `GSNPSID`/`GHWPARAMS0`; **chưa bật DMA/event ring** |
| DWC3 TRB model | `IMPLEMENTED / UNTESTED` | `src/trb.rs` |
| WCN3990 BT H4 TLV model | `IMPLEMENTED / UNTESTED` | `src/bt_fw.rs`; `0xfc20/0x1e`, 243 B/segment, pace 25 ms @115200 |
| `usb-rea` | `BUILD+TEST OK` | `usb-rea==0.7.28` demo OK; `docs/QEAF_USB_RE.md`; **chưa có capture USB thật** |
| eMMC SDHCI MSM v5 (`7c4000.sdhci`) + GPT | `IMPLEMENTED / UNTESTED` | `src/block.rs`, `src/gpt.rs`, `src/fastboot_backend.rs`: PIO CMD17/24, CSD/EXT_CSD, GPT CRC32, read-back verify mỗi block; host tests pass, **chưa xác nhận trên phần cứng** |
| DWC3 DMA/event-ring gadget transport | `VERIFIED (device)` (enum + `getvar` đơn/nhiều gói) | `src/usb_gadget.rs` theo mô hình persistent transfer resource của vendor DWC3 (pre-start slot 0, LINK TRB, `LST=0`, `CSP` OUT, No-Response `UPDATETRANSFER`, dọn `HWO=0` trên `XferInProgress`/`XferComplete`, hoãn OUT khi lô IN trước chưa xong). Windows bind `Android Bootloader Interface` `Status OK`. Lúc 21:01 UTC+7 (`boot-qeaf.img` `fa4e1418…`): `fastboot getvar product` = `violet` (`rc=0`), `serialno` = `ca1af25d` (`rc=0`), **`getvar all` `rc=0` đủ 8 dòng INFO + `OKAY` trong 6 ms**, `dep_cmd_errs=0` |
| Log pstore RAM (không ghi eMMC) | `VERIFIED (device)` | QEAF ghi `QEAFLOGD` vào `persistent_ram` console zone `0xa1600000` (`sig=0x43474244`, CRC32 khớp); recovery mount `pstore` đọc `console-ramoops-0` qua SSH, không đụng eMMC/`misc` BCB |
| Crash tự về recovery (`QEAFEXCP`) | `BUILD+TEST OK` (đã nằm trong kernel đã nạp) | `src/crash_reboot.rs`: panic handler + `rust_exception` (cả 16 vector) ghi `esr/far/elr/line/sp` vào pstore rồi tự warm-reset về recovery thay vì treo `wfi` vô hạn |
| Watchdog phần cứng APSS tự cứu (`src/watchdog.rs`) | `VERIFIED (device)` | WDT `0x17c10000` 8 s trong cửa sổ USB debug, pre-arm PMIC recovery warm reset + IMEM `0x146aa65c=0x77665502`; đã tự warm-reset về recovery giữ nguyên pstore DDR ở Run 5 & Run 6 (không cần tắt nguồn thủ công), disarm đúng trước reset bình thường ở Run 7 |
| Hệ thống tệp IXFS v1 (`qeaf-ixfs`) | `BUILD+TEST OK` (host + cross `no_std`, chưa nối eMMC trên máy) | `boot/crates/qeaf-ixfs`: `no_std` zero-alloc; superblock kép A/B theo `generation` + CRC32; FAT `u32` (`FAT_FREE`/`FAT_END`); inode 64 B + CRC32; dirent 64 B (tên ≤ 52 B) + CRC32; ghi file đổi chain mới trước rồi giải phóng chain cũ; chặn `.`/`..`; duyệt chuỗi giới hạn theo `total_blocks` (không lặp vô hạn). 8/8 unit test pass |
| UEFI fastboot mode | `NOT IMPLEMENTED` | Engine có, chưa nối USB |
| Syscall compatibility layer cho `native/crates` | `NOT IMPLEMENTED` | Binary hiện tại là `aarch64-unknown-linux-musl`, **không chạy trực tiếp** trên kernel bare-metal |
| Sao lưu/khôi phục thiết bị | `VERIFIED (device)` | `tools/qeaf_backup.py`, `out/backups/2026-12-25-pre-qeaf-baremetal/` (boot/recovery/misc, `sha256sum -c` OK), `docs/QEAF_FLASH_BACKUP_PLAN.md` |

## 3. Bằng chứng phần cứng dùng để port driver

Nguồn: OTA DTB `violet` (`/root/build/violet-ota/dtb.img`, FDT v17, 2661 node)
và vendor kernel `core.h`.

- USB primary active: `ssusb@a600000` → `dwc3@a600000` (`snps,dwc3`, `okay`).
  Secondary `hsusb@a800000` **disabled** dù child `dwc3@a800000` ghi `okay` →
  phải kiểm `status` của **mọi tổ tiên**.
- USB GDSC `0x10f004`: clear `SW_COLLAPSE_MASK` bit 0, poll `PWR_ON_MASK` bit 31.
- GCC base `0x00100000`: `USB30_PRIM_MASTER_CBCR 0xf010`, `SLEEP 0xf014`,
  `MOCK_UTMI 0xf018`, `CFG_NOC_AXI 0xf078`, `AGGRE_AXI 0xf07c`,
  `PHY_AUX 0xf050`, `PHY_COM_AUX 0xf054`, `AHB2PHY_WEST 0x6a004`,
  `CLKREF 0x8c014`, `USB30_PRIM_BCR 0xf000`, `QUSB2PHY_PRIM_BCR 0xd000`.
- DWC3: `GCTL 0xc110` (`PRTCAP_DEVICE = 2 << 12`), `GSNPSID 0xc120`,
  `GHWPARAMS0 0xc140`, `DCFG 0xc700`, `DCTL 0xc704`, `DSTS 0xc70c`,
  `GUSB2PHYCFG 0xc200` (clear `SUSPHY` bit 6, `USBTRDTIM`), event ring
  `GEVNTADRLO 0xc400` … `GEVNTCOUNT 0xc40c`.
- QUSB2 PHY `0x88e2000`: chuỗi init `(value, offset)` lấy từ DT:
  `(0xc8,0x80) (0xb3,0x84) (0x83,0x88) (0xc0,0x8c) (0x30,0x08) (0x79,0x0c)
   (0x21,0x10) (0x14,0x9c) (0x9f,0x1c) (0x00,0x18)`; `PLL_STATUS 0x38` bit 5.
- GICv3: GICD `0x17a00000`, GICR `0x17a60000`, stride `0x20000`.
- Timer `/soc/timer`: `clock-frequency = 19200000`.
- UART console `0x880000` TX FIFO `+0x700` (đã chạy trên máy).
- Reserved: `cont_splash_region 0x9c000000` (0xf00000), `ramoops 0xa1600000` (0x800000).
- SPMI v5: `core 0xc440000/0x1100`, `chnls 0xc600000`, `obsrvr 0xe600000`,
  `cnfg 0xc40a000`, `ee = 0`; APID map `core + 0x900 + 4*i`, ownership `cnfg + 0x700 + 4*i`.

## 4. Chính sách fastboot

`boot/crates/qeaf-fastboot/src/lib.rs`:

- `DEFAULT_ALLOWLIST = &["boot", "recovery", "dtbo", "vendor_boot"]`.
- Từ chối phân vùng nhạy cảm: `xbl`, `abl`, `modem`, `persist`, `userdata`,
  `misc`, `vbmeta`; từ chối `flashing unlock/lock`.
- `flash` cần **cả** allowlist **và** `FlashBackend::can_flash() == true`.
  Chưa có driver UFS/eMMC → `FAIL` rõ ràng, không giả vờ thành công.

## 5. Thứ tự công việc tiếp theo

1. Xác minh SMMU bypass / stream mapping cho DWC3, rồi mới bật event ring + TRB
   + `DCTL.RUN_STOP` và nối fastboot qua USB; dùng `usb-rea` đối chiếu capture.
2. Viết UFS (`ufshc@1d84000`) hoặc SDHCI (`0x7c4000`) block driver để mở
   `FlashBackend`, kèm đọc GPT + verify SHA-256 trước khi ghi.
3. Bổ sung UEFI fastboot mode dùng chung state machine `qeaf-fastboot`.
4. Xây syscall compatibility layer (Linux-musl ABI tối thiểu) để giữ nguyên
   phần UI/userspace hiện có chạy trên kernel QEAF; nếu không, viết lại UI trên
   framebuffer console/dashboard của `kernel-qeaf`.
5. **Chỉ flash sau khi người dùng xác nhận rõ**, từng bước có ảnh backup và
   đường khôi phục qua fastboot stock trong ABL đã ký.

## 6. Bản đồ 7 hạng mục phát triển (yêu cầu của ngườidùng, không Linux/Android)

| # | Hạng mục | Hiện trạng trong mã nguồn | Việc tiếp theo cụ thể |
|---|---|---|---|
| 1 | Trình khởi động UEFI tùy chỉnh | `boot/uefi` (`qeaf-uefi` PE32+ AArch64: ConOut, GOP, LoadedImage, DTB, `ExitBootServices`, jump với `x0` DTB / `x1` BootInfo) + `boot/bootloader` (stage-2 ARM64, cpio+SHA-256) đều `BUILD+TEST OK` | Nối `qeaf-fastboot` vào chế độ UEFI fastboot trên USB (mục roadmap #3 cũ); đóng gói chuỗi ABL → `boot/uefi` hoặc ABL → stage-2 rõ ràng, không sửa `xbl`/`abl` ký sẵn |
| 2 | Nhân ARM64-bit | `kernel-qeaf` (`no_std`, entry `.head` đúng Linux arm64 Image header để ABL nạp, `ARM\x64` tại `0x38`, `_start` tại `0x40`) chạy trên SM6150, vẽ framebuffer, đọc SPMI/PMIC, chạy DWC3 USB gadget (fastboot `getvar` đơn và `getvar all` đã pass trên máy thật); `_start` có tự dồn địa chỉ 2 lượt cho mọi con trỏ tuyệt đối khi ABL nạp lệch base; có watchdog phần cứng tự về recovery khi kẹt | Giữ chuẩn entry và bước self-relocation; tách lớp board init khỏi chế độ debug dashboard để trả về boot đồ họa bình thường |
| 3 | Đa nhiệm và bộ nhớ ảo | `src/paging.rs` + `src/mmu.rs` (identity map 4 GiB, Device-nGnRE / Normal WB / NC) `BUILD+TEST OK` nhưng MMU bật trên máy còn treo tại mốc `042`; chưa có scheduler/context switch | Điều tra lỗi treo bật MMU (MAIR/TCR/TTBR0/TLBI + cache clean page tables + bảo vệ MMIO framebuffer/Device); sau đó viết module `sched` (TSS/Task context `x19..x30`, `sp`, round-robin timer tick qua GICv3) |
| 4 | Desktop lấy cảm hứng từ Windows 11 | UI hiện hành (`tools/shell` VQE shell + `tools/ui-kit`) giữ nguyên 100% (`git diff` rỗng); baremetal mới có `early_screen` dashboard | Xây compositor/desktop `no_std` riêng trên framebuffer (taskbar, Start menu, cửa sổ bo góc mica-like bằng alpha blend phần mềm) và chạy UI shell hiện có phía trên lớp tương thích — không sửa mã `tools/shell`, `tools/ui-kit` |
| 5 | Hệ thống tệp IXFS tùy chỉnh | Đã tạo `boot/crates/qeaf-ixfs` (`qeaf_ixfs`), `no_std`, 8/8 test pass + cross `aarch64-unknown-none` OK | Nối với block backend (SDHCI/eMMC hoặc UFS `0x1d84000`) trên vùng/partition riêng được cấp phép, sau đó mount làm rootfs thử nghiệm đọc/ghi |
| 6 | Mạng và trình điều khiển phần cứng | 20 crate `drv-*` `no_std` trong `tools/drives-rs/crates` + SPMI, PMIC, eMMC/GPT, DWC3 USB gadget trong `kernel-qeaf`. Chưa có network stack baremetal | Viết stack mạng `no_std` (Ethernet II → ARP → IPv4 checksum → UDP/TCP → DHCP) chạy trên USB CDC/RNDIS hoặc Wi-Fi để cuối cùng chạy SSH ngay trong QEAF (không qua recovery) |
| 7 | Hỗ trợ API sơ bộ | `qeaf-boot-protocol` có ABI `BootInfo` v1 (`x0` DTB, `x1` `BootInfo*`); chưa có bảng syscall baremetal | Định nghĩa syscall ABI bản thân (`svc #0`, bảng số syscall tối thiểu: write/read/exit/yield/open/close/brk) + bộ xử lý trap frame trong `kernel-qeaf`, kiểm thử host bằng mock trap frame |

## 7. Ghi chú định dạng IXFS v1 (tóm tắt spec trong crate)

- Đơn vị sector 512 B. Sector 0 và 1 là hai bản superblock dự phòng, chọn bản hợp lệ
  (magic `IXFSv1\0\0`, CRC32 trên bytes `32..512`) có `generation` cao nhất. Mỗi lần
  commit ghi vào slot đối diện (`slot ^ 1`) rồi đọc lại kiểm tra trước khi chuyển con trỏ.
- FAT: mỗi phần tử `u32` ứng với 1 data block; `0..total_blocks` là chỉ số block kế,
  `0xFFFF_FFFE` là trống (`FAT_FREE`), `0xFFFF_FFFF` là cuối chuỗi (`FAT_END`).
- Inode 64 B (`8` inode/sector), CRC32 trên bytes `0..60`; inode 1 là thư mục gốc `/`.
- Thư mục: các data block chứa `8` dirent 64 B; `name_len` tối đa 52, CRC32 trên `0..60`.
  Thư mục giữ các data block đã cấp ở mức high-water để tái dùng slot (không co lại mỗi lần xóa).
- Ghi đè file: cấp và ghi chuỗi block mới hoàn chỉnh trước, cập nhật inode CRC, rồi mới
  giải phóng chuỗi cũ — an toàn hơn khi mất điện giữa lần ghi.
