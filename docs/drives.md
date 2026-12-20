# Tích hợp driver/firmware `REDMI-NOTE-7-PRO/drives` vào NovaLinux

Nguồn: `D:\os-system\REDMI-NOTE-7-PRO\drives` — workspace Rust `no_std` gồm 19
crate cho Xiaomi Redmi Note 7 Pro (`violet`, SM6150). LinuxViolet đã vendor
toàn bộ crate + tài liệu gốc vào `tools/drives-rs/` và bổ sung crate `drv-os`
để dùng được trong hệ điều hành nhiều lớp: kernel/driver bridge, firmware,
language runtime và các hệ thống phân tán.

## 1. Kiến trúc phân lớp

| Lớp | Thành phần | Vai trò trên NovaLinux |
|---|---|---|
| OS kernel + driver | Linux 4.14 SM6150 (`/root/lineageos-src/kernel/xiaomi/sm6150`) + 19 crate `drv-*` (`no_std`) | Kernel giữ quyền sở hữu thanh ghi/IRQ/DMA thật. Các crate bare-metal (`drv-display`, `drv-touch`, `drv-gpu`, `drv-usb`, `drv-storage`, `drv-power`, `drv-wireless`, `drv-audio`, `drv-camera`, `drv-telephony`, `drv-fingerprint`, `drv-ir`...) được giữ nguyên `no_std`, test trên host bằng fake bus và sẵn sàng cho bring-up/kernel Rust; không có crate nào ghi `/dev/mem` từ user-space. |
| HAL / driver census | `drv-hal` + `drv-os::hal` | 27 feature (`screen`, `touch`, `gpu`, `charger`, `battery`, `usb`, `storage`, `sensors`, `rotation`, `flashlight`, `power-key`, `volume-keys`, `bluetooth`, `wifi`, `haptics`, `audio`, `camera`, `deep-sleep`, `gps`, `infrared`, `headset`, `calls`, `sms`, `mobile-data`, `cpu-frequency`, `fingerprint`, `fm-radio`), thứ tự boot `INIT_ORDER`, đối chiếu với giao diện kernel thật (`/sys`, `/dev`, `/proc`) để trả trạng thái `READY`/`DEGRADED`/`FAILED`/`DEFERRED`. |
| Firmware | `drv-fw` + `drv-os::firmware` | Parser ELF32/64, Qualcomm MDT split image (`adsp.mdt` + `.b00..bNN`), WCN3990 `bdwlan.bin`, manifest 11 firmware violet; không nhúng blob, chỉ đọc slice từ partition/rootfs. |
| Language runtime | `drv-os` rlib + C ABI `include/nova_drives.h` + `libnova_drives.a` | Rust crate `nova_drives` dùng trực tiếp bởi app/tool Rust; C ABI ổn định cho C/C++/QEAF runtime/ngôn ngữ khác, gồm bảng `qeaf_drives_api_v1` tương thích header SDK `qeaf_drives_api.h`. |
| Distributed systems | `nova-drives --json`, `nova-drives serve`, protocol codecs | Mọi lệnh có JSON; `serve` là line-protocol NDJSON qua stdin/stdout (bọc được qua SSH/Unix socket/mạng nội bộ); codec NMEA 0183, SMS PDU 3GPP 23.040, IR NEC/RC5/Samsung, QMI TLV và các policy model thuần, không phụ thuộc OS. |

Ghi chú quan trọng: các module `drv-*` có bản đồ thanh ghi "Reconstructed"
(xem `tools/drives-rs/docs/PORTING.md`). Trên NovaLinux, đường điều khiển
phần cứng thật vẫn là driver Linux 4.14 hiện có; phần Rust dùng cho logic
protocol/model/firmware/HAL và cho kernel bring-up tương lai. Không tuyên bố
đã thay driver kernel bằng bare-metal Rust nếu chưa có log/đo trên máy.

## 2. CLI `nova-drives`

Cài trong rootfs tại `/usr/bin/nova-drives` (build từ `tools/drives-rs`).

| Lệnh | Việc |
|---|---|
| `nova-drives hal` | Bảng 27 feature: stage, state, driver, evidence; `--json` cho API |
| `nova-drives fw manifest` | Danh mục 11 firmware violet (nguồn, mount, bắt buộc, mục đích) |
| `nova-drives fw inspect <file>` | Kiểm ELF/MDT/BDF, liệt kê segment `.bNN`, vaddr, kích thước |
| `nova-drives fw verify <file.mdt>` | Kiểm đủ file segment `.b00..bNN` cạnh `.mdt` và đúng kích thước |
| `nova-drives gnss <line>...` | Parse NMEA GGA/RMC, ghép fix (lat/lon 1e-7, alt mm, sat, HDOP, UTC, speed/course) |
| `nova-drives sms decode <pdu-hex>` | Giải mã SMS-DELIVER (GSM7/UCS2, BCD sender, timestamp, concat UDH) |
| `nova-drives sms encode <dest> <text...>` | Mã hoá SMS-SUBMIT (tự chọn GSM7/UCS2) ra hex |
| `nova-drives ir <nec\|rc5\|samsung> <addr> <cmd> [toggle]` | Sinh pattern mark/space µs + carrier 38 kHz; NEC tự giải mã ngược |
| `nova-drives qmi <hex>` | Parse QMI header 7 byte + danh sách TLV |
| `nova-drives battery [mv ma [dt_ms [capacity_mah]]]` | Model OCV + coulomb counting; không tham số thì đọc sysfs |
| `nova-drives charger <temp_c> [usb_type]` | Chính sách JEITA + bảng thermal mitigation SMB5 |
| `nova-drives rotation <gx> <gy> [auto]` | Orientation policy (deadband 250 mg, dominance 1.30×) |
| `nova-drives cpufreq <big\|little> <khz> [temp_c]` | Chọn OPP Kryo 460 + trần nhiệt |
| `nova-drives storage` | Đọc CID/CSD eMMC từ sysfs, giải mã bằng `drv-storage` |
| `nova-drives restart-reason <magic>` | Giải mã IMEM boot reason (`0x77665502` = recovery, ...) |
| `nova-drives serve` | Line server: nhận lệnh, trả `{"ok":true,"result":...}` mỗi dòng |
| `nova-drives version` | CLI/API version |

Ví dụ:

```sh
nova-drives hal
nova-drives --json fw manifest
nova-drives fw inspect /vendor/firmware_mnt/image/adsp.mdt
nova-drives fw verify /vendor/firmware_mnt/image/adsp.mdt
nova-drives --json gnss '$GNGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*59'
nova-drives --json sms decode 00040b914819325476f800004160102100701205e8329bfd06
nova-drives --json ir nec 4 8
nova-drives --json battery 4000 -300 1000 4000
nova-drives --json rotation 900 0 1
```

`NOVA_DRIVES_ROOT=<dir>` đổi gốc `/` cho các probe sysfs/proc (dùng cho test
và chẩn đoán offline). `nova-drives serve` nhận đúng cú pháp bỏ tiền tố
`nova-drives`, ví dụ:

```text
fw manifest
rotation 0 900 1
quit
```

→ mỗi dòng một JSON `{"ok":true,"result":...}`; lỗi trả
`{"ok":false,"error":"..."}`. Không có xác thực mạng trong `serve` — chỉ dùng
trên stdio/SSH/kênh tin cậy hoặc bọc bởi service có kiểm soát truy cập.

## 3. Thư viện C FFI và language runtime

Header: `tools/drives-rs/include/nova_drives.h` (kèm bản sao
`qeaf_drives_api.h` của SDK). Thư viện tĩnh: `libnova_drives.a` (build cho
host hoặc `aarch64-unknown-linux-musl`; linker `rust-lld` cấu hình trong
`tools/drives-rs/.cargo/config.toml`).

- **`qeaf_drives_api()`** — hiện thực `qeaf_drives_api_v1` (size, abi_version,
  `count()=27`, `info(i, &qeaf_drive_info_t)`, `report(buf, cap)`): bảng census
  read-only đúng hợp đồng `tools/qeaf/include/qeaf_drives_api.h`, không lộ
  pointer/register ra ngoài core. `device_class = feature_index + 1`; `state`
  là `READY`/`DEGRADED`/`FAILED`/`DEFERRED`.
- **HAL/firmware**: `nova_drives_hal_report/json`, `nova_drives_fw_manifest`,
  `nova_drives_fw_inspect`, `nova_drives_fw_verify_mdt`.
- **Protocol**: `nova_drives_gnss_parse`, `nova_drives_sms_decode/encode`,
  `nova_drives_ir_encode`, `nova_drives_qmi_inspect`.
- **Model**: `nova_drives_battery_estimate`, `nova_drives_rotation_decide`,
  `nova_drives_cpufreq_pick`, `nova_drives_charger_jeita`,
  `nova_drives_storage_sysfs`.

Quy ước: hàm trả text/JSON ghi vào buffer caller cấp và trả số byte đã ghi
(`>0`) hoặc mã âm; mọi hàm `panic-free` ở biên C, không cấp phát xuyên ABI.

```sh
# Build host library + CLI và kiểm thử toàn bộ
cd tools/drives-rs
bash test-host.sh

# Build cho thiết bị (aarch64 static musl, rust-lld)
bash build.sh        # -> target/aarch64-unknown-linux-musl/release/nova-drives
                     #    target/aarch64-unknown-linux-musl/release/libnova_drives.a
```

```c
#include "nova_drives.h"

const qeaf_drives_api_v1 *api = qeaf_drives_api();
qeaf_drive_info_t info;
if (api && api->info(0, &info) == 0) {
    /* info.name, info.state, info.device_class, info.last_error */
}
```

Rust runtime khác có thể dùng trực tiếp crate `nova_drives` (`tools/drives-rs/crates/drv-os`)
hoặc 19 crate `drv-*` gốc; tất cả crate giữ `#![cfg_attr(not(any(test, feature = "std")), no_std)]`.

## 4. Kernel/driver bridge và trạng thái HAL

`drv-os::hal::census()` đối chiếu 27 feature của `drv_hal::violet_registry()`
với giao diện Linux thật:

- `READY`: có node/sysfs chứng minh driver kernel đang phục vụ (ví dụ
  `/dev/dri/card0`, `/sys/class/leds/led:torch_0`, `wlan0`, `mmcblk0`).
- `DEGRADED`: kernel có node nhưng chưa đủ đường userspace/calibration
  (`kgsl`, `hci0`, card audio `sm6150`, modem PIL, camera node...).
- `FAILED`: thiếu node/driver (ví dụ chưa bind cảm biến, GNSS, fingerprint).
- `DEFERRED`: logic/protocol đã có nhưng kernel binding chưa có (IR).

Đây là census chỉ đọc; không thay thế `DRIVER_STATUS.md`/`HARDWARE_AUDIT.md`
và không thực hiện ghi thanh ghi. Raw MMIO/SPMI/I2C traits trong `drv-core`
chỉ dùng với fake bus trong test hoặc kernel bare-metal tương lai.

- **Terminal khởi động:** `/init` chạy `/usr/bin/nova-drives hal` và
  `fw verify`/`fw inspect` trên firmware thật (`adsp.mdt`, `modem.mdt`,
  `wlanmdsp.mbn`, `bdwlan.bin`, TAS2563, QCA BT) ngay trước khi mở shell, ghi
  từng dòng `[ OK ]`/`[WARN]`/`[FAIL]`/`[DEF ]` trong `/run/boot-log` cho
  `nova-boot` (gõ chậm kiểu terminal) và tổng kết READY/DEGRADED/FAILED/
  DEFERRED; bản HAL đầy đủ kèm evidence lưu `/run/boot-hal.txt` →
  `/opt/state/boot-hal.txt`.

## 5. Kiểm thử

- `cargo test --workspace` trong `tools/drives-rs`: **296 test pass** (280 test
  từ 19 crate upstream + 16 test `drv-os`/regression: HAL probe, firmware
  ELF/MDT/BDF + split MDT offset ngoài `.mdt`, GNSS, SMS, IR, QMI, battery,
  charger, rotation, cpufreq, storage CID ngày sản xuất).
- `bash test-host.sh`: build host + C FFI smoke (`FFI_SMOKE_PASS`) + CLI/JSON +
  `serve` line protocol → **`DRIVES_OS_HOST_OK`**.
- `bash build.sh` (`aarch64-unknown-linux-musl`, linker `rust-lld`):
  `nova-drives` ELF aarch64 static 515.240 B, `libnova_drives.a` 25.614.612 B.
- `build/make_rootfs.sh` rc=0, cài `nova-drives` (musl static 515.240 B,
  sha256 `6dbaf48ad94682c54e65a294dd7654b208425de2b7ce0cba670528098ad5fd8f`)
  vào `/usr/bin/nova-drives`; initramfs LZMA 29.514.760 B.
- **Build + flash qua recovery (2026-12-19 09:04 UTC+7):**
  `boot-novalinux.img` 49.082.368 B sha256
  `0733aa4364ed175ac5bc8d4409c1ac65742fb5ad1b8c75ce532e5bb9aab0ab0d`;
  `recovery-novalinux.img` 24.584.192 B sha256
  `3c20cef97430bdc2cb902bb3a9a990564bcbb24d31260234cc1d1ecfe4dd8c38`.
  Flash `boot`/`recovery` bằng `flash-image` đều `VERIFIED` và đọc lại byte
  for byte; reboot về `violet-linux` khớp hash `/usr/bin/nova-drives`.
- **Kiểm thử trên thiết bị thật (`violet-linux`, kernel 4.14.357):**
  - `nova-drives hal`: 27 feature — READY: screen, touch, charger, battery, usb,
    storage, flashlight, power-key, volume-keys, haptics, cpu-frequency;
    DEGRADED: gpu, rotation, bluetooth, audio, camera, deep-sleep, headset,
    calls, sms, mobile-data; FAILED: sensors, wifi (chưa có `wlan0` lúc test),
    gps, fingerprint, fm-radio; DEFERRED: infrared. Mỗi dòng kèm evidence
    `/dev`/`/sys`/`/proc` thật.
  - `fw inspect /lib/firmware/adsp.mdt`: ELF32 machine 164, 29 program header,
    28 segment file `b00..b27`, relocatable, `total_mem_size=31.453.559`,
    `address_range=0x62191000..0xf073e000`; `fw verify` →
    `{"ok":true,"segments":28,"issues":[]}`. `modem.mdt` verify →
    `{"ok":true,"segments":28,"issues":[]}`. `wlanmdsp.mbn` ELF32 machine 164;
    `bdwlan.bin` version `67371009`; `tas2563_uCDSP.bin` là dữ liệu calibration
    thô (không nhận dạng ELF/BDF, đúng kỳ vọng).
  - Protocol/model: GNSS fix `lat_e7=481173000`, `lon_e7=115166667`, 8 vệ tinh;
    SMS decode `hello` + encode PDU; IR NEC `addr=4 cmd=8` (67 edges); QMI
    `message_id=38`; charger `jeita=normal` 3000 mA; rotation landscape 90°;
    cpufreq chọn 1.363.200 kHz ở 75°C; restart-reason `recovery`; `serve` trả
    NDJSON đúng và `{"ok":false,...}` cho lệnh sai.
  - `storage`: MID `0x90`, product `hDEaP3`, serial `0xca1af25d`,
    `month=10 year=2018` (khớp `/sys/block/mmcblk0/device/date`),
    `sysfs_size_bytes=125074145280`; `csd_capacity_bytes=2147483648` chỉ là
    trường CSD legacy 2 GiB (dung lượng thật lấy từ sysfs/EXT_CSD).
  - Face ID: `nova-faceid selftest` → `FACEID_SELFTEST_PASS same=979 diff=377
    motion=305 threshold=760`; `nova-faceid status` →
    `UNAVAILABLE reason=no_camera_driver` (camera nội bộ stock chưa có capture);
    `nova-camera --scan` → `cameras: 0`.
  - Lưu ý gauge pin: lúc test `voltage_now=4427 mV`, `sysfs_capacity=2`,
    `sysfs_status=Charging` trong khi model OCV báo 100% (gauge kẹt 2% đã ghi
    trong `DRIVER_STATUS.md`); lệnh `battery` xuất cả `percent` model và
    `sysfs_capacity` để đối chiếu.
- **Sửa lỗi phát hiện khi test thiết bị:**
  - `drv-fw`: tách `Elf::program_header_metadata()` khỏi
    `Elf::program_header()`; `Mdt` đọc metadata program header cho split image
    (`p_offset` nằm trong layout ghép, có thể lớn hơn kích thước `.mdt`), còn
    ELF đầy đủ vẫn bounds-check payload. Thêm regression test `.mdt` 9 KiB với
    offset 14.053.376.
  - `drv-storage`: giải mã MDT CID đúng JEDEC (`month = MDT[15:12]`,
    `year_raw = MDT[11:8]`, cộng 16 nếu < 2010 theo JESD84-B451 như kernel),
    sửa ngày thật từ `5/1997` thành `10/2018`.

### Kiểm thử & triển khai driver/firmware thật (2026-12-19 11:17 UTC+7)

- **Kết quả HAL sau cập nhật (27 feature):** 12 `READY` (screen, touch, charger,
  battery, usb, storage, flashlight, power-key, volume-keys, wifi, haptics,
  cpu-frequency), 11 `DEGRADED` (gpu, rotation, bluetooth, audio, camera,
  deep-sleep, headset, calls, sms, mobile-data, fingerprint), 3 `FAILED`
  (sensors, gps, fm-radio), 1 `DEFERRED` (infrared).
- **Đã xử lý trong đợt này:**
  - `drv-os::hal` wifi: `dev/wlan` đã bind nhưng `wlan0` chưa lên (WLFW/BDF
    đang nạp ~80 s) → `DEGRADED` thay vì `FAILED`; khi `wlan0` lên → `READY`
    (`wifi-up.sh` còn ghi `[ OK ] wifi READY ...` vào `/opt/state/boot.log`).
  - `drv-os::hal` fingerprint: driver FPC1020 TEE đã probe (`soc:fpc1020`,
    sysfs `irq/hw_reset/device_prepare`) nhưng chưa có node char/TEE userspace
    → `DEGRADED` (`fpc1020 driver bound; no TEE/HAL userspace`).
  - `/init` symlink toàn bộ firmware trong `/modem/image` vào `/lib/firmware`
    (chỉ file chưa tồn tại): thêm `cdsp.mdt` + 9 segment, `venus`, `fpctzapp`,
    `goodixfp`...; bật CDSP bằng `/sys/kernel/boot_cdsp/boot` → dmesg xác nhận
    `8300000.qcom,turing: cdsp: Brought out of reset` lúc ~14,66 s.
  - `boot_firmware_check` kiểm cả 11 mục manifest: `adsp.mdt` (28 segment),
    `modem.mdt` (28), `cdsp.mdt` (9), `wlanmdsp.mbn` ELF32 164, `bdwlan.bin`
    version `0x04040001`, `tas2563_uCDSP.bin` raw 28.871 B, QCA BT 6 file;
    báo `[WARN] ... missing` cho 5 firmware chỉ có trên vendor partition
    (`a612_zap.mdt`, `a612_rgmu.bin`, `a630_sqe.fw`, `ipa_fws.mdt`,
    `CAMERA_ICP.elf`).
- **Kiểm thử host:** `cargo test --workspace` **296 pass** (thêm assert cho
  wifi/fingerprint `DEGRADED`), `test-host.sh` → `FFI_SMOKE_PASS`,
  `DRIVES_OS_HOST_OK`; `nova-drives` aarch64 musl 515.672 B sha
  `49987b94…`.
- **Build/flash:** initramfs LZMA `29.346.784 B` sha `07839f52…`;
  `out/boot-novalinux.img` `48.914.432 B` sha
  `fadad6cb07b94354ae3681edd9c5f8b883fa768541ea57c7d1e98a5ad5670216`;
  `out/recovery-novalinux.img` `24.584.192 B` sha
  `40f1f97a671b7bcb096448ae5e6350bf75e3595e3efc4c43254a78745c807aa9`;
  flash qua recovery `VERIFIED`, boot `violet-linux`, `/tmp/bootui.log` →
  `nova-boot: drm 1080x2340 double=1 flip=ok`; `/opt/state/boot.log` 57 dòng,
  `/opt/state/boot-hal.txt` cập nhật; shell Home `screen=1`; Wi-Fi lên
  `wlan0`/`READY` sau ~86 s.

## 6. Giới hạn

- Không kèm firmware blob; parser chỉ đọc firmware user cung cấp (từ rootfs
  hoặc partition).
- Các bản đồ thanh ghi gắn nhãn "Reconstructed" trong tài liệu upstream cần
  đối chiếu vendor header trước khi dùng thật trong kernel bare-metal.
- Không thực hiện thao tác TrustZone/secure-world, xác thực firmware hay nạp
  modem/ADSP; việc đó thuộc kernel/boot chain.
- `serve` không có TLS/xác thực; dùng qua kênh tin cậy hoặc service có kiểm
  soát truy cập.
- Một số feature chỉ có model/protocol (IR, GNSS, telephony, fingerprint);
  trạng thái kernel thật được phản ánh trung thực qua `hal` (`DEFERRED`/
  `FAILED`/`DEGRADED`).

## 7. Đồng bộ với nguồn `REDMI-NOTE-7-PRO/drives`

Kiểm tra ngày 2026-12-20: cả 19 crate đều có mặt với đủ file; nội dung giống
nhau trừ 3 file mà bản trong `tools/drives-rs` **mới hơn**:

- `drv-fw/src/elf.rs`: thêm `program_header_metadata()` để đọc ảnh Qualcomm
  MDT chia segment (payload nằm ở các file `.bNN` bên cạnh).
- `drv-fw/src/mdt.rs`: dùng metadata API đó cho segment kind/vaddr/file.
- `drv-storage/src/lib.rs`: giải mã CID eMMC theo JEDEC (EXT_CSD rev ≥ 5) và
  thêm test với CID thật của violet.

Không có mã nào trong nguồn REDMI cần port thêm. Các tính năng phần cứng
chưa chạy là do thiếu driver kernel được bật hoặc thiếu dịch vụ userspace -
xem `COMPATIBILITY_MATRIX.md` và `nova-drives hal`.
