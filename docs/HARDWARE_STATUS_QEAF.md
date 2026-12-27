# Trạng thái phần cứng QEAF — cập nhật 2026-12-27 (07:07 UTC+7)

Báo cáo đối chiếu từng hạng mục phần cứng của Redmi Note 7 Pro (`violet`, Snapdragon 675 / SM6150), tách rõ **ba lớp thực tế khác nhau** để không trộn lẫn kết quả chạy trên Linux cũ với OS bare-metal:

1. **Trên `kernel-qeaf` bare-metal (pure Rust `no_std`, không nhân Linux, không Android)** — hệ điều hành đang chạy thật trên máy với `nova-shell` prebuilt nguyên bản tại EL0.
2. **Trên bản Linux cũ (LineageOS kernel 4.14)** — chỉ là tham chiếu thiết bị phần cứng có thể chạy tới đâu trước đó, **không** có nghĩa là chạy trong OS Rust.
3. **Thư viện driver/model Rust `no_std` trong `tools/drives-rs/`** — đã có thuật toán/model kiểm thử host, chưa hẳn nối vào lớp thanh ghi phần cứng bare-metal.

## 0. Bối cảnh đo & các số giả lập cần lưu ý

- Khi audit, máy đang chạy **bản persistent UI** (`out/boot-qeaf.img` sha256 `1e10c23fa729cb7064e771d9d98145218516cd380c6ca714556f2e7a246c449c`, 7.507.968 B, nạp vào `p76`, `misc` BCB toàn 0 trước/sau khi nạp). Chế độ UI không bật USB RNDIS/SSH nên `192.168.42.1:22` không kết nối được từ xa; log phần cứng đọc qua pstore `QEAFLOGD` sau khi warm-reset về recovery.
- **Các giá trị hardcode giả lập trong `UiSys` (`kernel-qeaf/src/ui_sys.rs`) — KHÔNG phải số đo phần cứng:**
  - Pin: `capacity=78`, `voltage_now=4080000`, `current_now=-210000`, `temp=285`; USB charger: `online=0`, `status=Discharging`.
  - CPU: `online=0-7` và `scaling_cur_freq=2208000` kHz — thực tế chế độ UI mới chạy **1 nhân CPU** ở tần số mặc định ABL bàn giao, chưa có SMP và chưa có driver cpufreq.
  - Bluetooth: địa chỉ `00:00:00:00:00:00` (`hci0` chỉ là node giả).
  - `/proc/meminfo` và `/proc/stat` là chuỗi mẫu tĩnh.
- **Chế độ cần lưu ý khi đọc RingLog:** `ui_svc_hook` ghi dòng `open[N] <path>` **trước khi** gọi `k.handle_trap(tf)` — tức là bản ghi lượt thử mở của `nova-shell`, không phải bằng chứng `openat` trả về fd thành công.
- Bằng chứng đã chạy thật trong Run 5 (`uistest=1`, pstore `out/usb-logs/qeaf-pstore-20261227-065650.txt`): `nova-shell` chạy liên tục **>60 giây tại EL0** (`spsr=0x3c0`), **103.179+ syscall** (~1.660 lệnh/s), `mmap` `/dev/fb0` đúng `0x9a3f80` B (`1080*2340*4`), đọc `/sys/class/backlight/panel0-backlight/*`, quét `/opt/apps` với 4 app cài sẵn, touch Novatek I2C đọc **2.986 khung tin cảm ứng hợp lệ**, kết thúc bằng warm-reset sạch về recovery (`BCB=0`).
- Chỉ có 6 lệnh trả `-ENOSYS`: `nr=220` (`clone` flags `0x1200011` = `fork()` từ `system()`/`popen()` chạy helper nền). UI xử lý lỗi gọn và tiếp tục chạy.

**Quy ước ký hiệu cột `kernel-qeaf`:** ✅ chạy thật trên bare-metal · ⚠️ một phần / stub / chưa kiểm chứng đủ · ❌ chưa có driver chạy trong `kernel-qeaf`.

## 1. Bảng trạng thái chi tiết (bao phủ đủ 29 nhãn kiểm tra)

| # | Hạng mục | Trên `kernel-qeaf` bare-metal (đang chạy trên máy) | Bản Linux cũ (tham chiếu) & driver/model đã có |
|---|---|---|---|
| 1 | **Màn hình** | ✅ Xuất hình qua framebuffer ABL bàn giao (`0x9c000000`, 1080×2340, 32 bpp); `nova-shell` mmap `/dev/fb0`, kernel dọn D-cache mỗi 16 ms; độ sáng qua SPMI WLED5 `ok=true` (`FBIOBLANK` điều chỉnh WLED thật). Chưa tự init lại panel DSI `NT36672A` từ đầu, chưa có DRM page-flip / VSYNC IRQ. | ✅ VERIFIED DRM/KMS 1080×2340, backlight 0–4095. |
| 2 | **Cảm ứng** | ✅ Chạy phần cứng thật: driver GENI QUP I2C FIFO `0x884000` Rust tự viết, pinctrl TLMM GPIO4/5 + reset GPIO88; Novatek `0x01` ACK, đọc 2.986 khung tin hợp lệ, xuất sự kiện Protocol B vào `/dev/input/event0` (UI mở và query `EVIOCGABS` OK). Cần bạn chạm thực tế để xác nhận cuối tọa độ/UI nhận thao tác. | ✅ VERIFIED Novatek (`NVTCapacitiveTouchScreen`, `/dev/input/event1` trên Linux). |
| 3 | **Đồ họa GPU** (Adreno 612) | ❌ Chưa có driver GPU bare-metal — UI đang render **CPU** vào shadow buffer `vqe_display` rồi flush lên framebuffer. | ⚠️ KGSL + devfreq chạy trên Linux cũ; Turnip Vulkan `Adreno 612` chạy được thí nghiệm WSI W1/W2 (2026-12-24), UI Linux cũ vẫn render CPU. Có crate `no_std` `drv-gpu`. |
| 4 | **Sạc** | ❌ Chưa có driver charger SMB/PM6150 bare-metal; `UiSys` trả `Discharging` và `usb/online=0` cứng. | ⚠️ Charger `smblib` đọc được (`PARTIAL`, chưa policy sạc). Có model JEITA/charger trong `drv-power` (`no_std`). |
| 5 | **Mức pin** | ❌ Chưa đo thật — `UiSys` đang trả hằng số giả lập 78% (xem mục 0). | ⚠️ Đã sửa lỗi QG kẹt SDAM 2% trên Linux cũ (24/12, live `capacity=100`, `voltage_now≈4.29–4.43 V` lúc pin đầy); thuật toán OCV + coulomb đã có trong `drv-power`, chỉ cần nối thanh ghi SPMI/ADC bare-metal. |
| 6 | **USB** | ⚠️ Driver DWC3 + fastboot bare-metal Rust tự viết **đã verified trên phần cứng thật** (`getvar product/serialno/all` đều `rc=0` ngày 26/12) ở luồng `qeaf.usb=1` (tự warm-reset về recovery sau 20 s). Trong chế độ UI hiện tại **không mở USB gadget** (không RNDIS/SSH/MTP). | ✅ Linux cũ: MTP (~35–40 MB/s, hash hai chiều khớp), RNDIS, ACM VERIFIED; OTG host PARTIAL. |
| 7 | **Bộ nhớ** (RAM, eMMC, microSD) | ⚠️ **RAM:** MMU TTBR0/TTBR1, heap buddy 256 MiB, user pool 512 MiB hoạt động thật (cấp trang cho ELF/stack/mmap ổn định); `/proc/meminfo` là chuỗi mẫu. **eMMC:** driver SDHCI PIO (`block.rs`) + GPT (`gpt.rs`) đã đọc thật ở luồng fastboot, nhưng trong UI chỉ dùng **RAMFS** (unpack CPIO 67 file/29 thư mục vào RAM, mất khi reboot), chưa mount ext4/IXFS lên eMMC. | ✅ eMMC `mmcblk0` ~116 GB (`/opt` ext4) VERIFIED; microSD PARTIAL (chưa cắm thẻ); crate `drv-storage` đọc CID/CSD và hệ tệp `qeaf-ixfs` đã có và pass test. |
| 8 | **Cảm biến** (accel/gyro/prox/light/từ kế) | ❌ Chưa có driver cảm biến bare-metal. | ❌ Linux cũ cũng **MISSING** (chỉ probe được IIO VADC của PMIC; cảm biến chưa bind SSC/SLPI và thiếu blob/daemon). Có thuật toán policy `drv-sensors` chưa nối phần cứng. |
| 9 | **Xoay màn hình** | ⚠️ Xoay **phần mềm** của `nova-shell` (Control Center → Xoay, `/opt/state/rotation`) về cơ chế chạy được vì UI tự xoay pixel CPU vào framebuffer; chưa test lưu trạng thái qua reboot trên RAMFS. Xoay **tự động theo cảm biến** chưa có (do mục 8). | ✅ Xoay phần mềm `nv_set_rotation` + `/opt/state/rotation` VERIFIED. |
| 10 | **Đèn pin** (Torch / Flash LED) | ❌ Chưa có node `led:torch_*`, `led:flash_*`, `led:switch_*` trong `UiSys` (`openat` trả `-ENOENT`). Chưa điều khiển đèn pin trên `kernel-qeaf`. | ✅ Linux cũ VERIFIED — phải bật cả `led:switch_0|1` mới sáng thật; logic 3-bit + derate nhiệt 1000/500/200 mA (60/80 °C) đã port trong `drv-power`. |
| 11 | **Phím nguồn, Phím âm lượng** | ⚠️ `KeyPoller` chạy mỗi 20 ms với debounce 2 mẫu, đẩy `EV_KEY` (Nguồn 116, VolDown 114, VolUp 115) vào `/dev/input/event1` mà UI đã mở. Địa chỉ đã đối chiếu chuẩn vendor: PON `0x810` (`0x0800` sid 0) và PM6150L GPIO2 `RT_STS` `0xc110` (offset `0x10` trên trang `0xc100`, đúng `PMIC_MPP_REG_RT_STS` trong `pinctrl-spmi-gpio.c`). **Chưa kiểm chứng bằng cú bấm thật:** Run 5 log `rt=0x0` và `spmi_read` đang nuốt lỗi SPMI thành `None`→0 nên không phân biệt được trạng thái nhả với lỗi đọc. Lệnh thoát giữ VolUp+VolDown 3 s cũng phụ thuộc VolUp đọc đúng. | ✅ Linux cũ `gpio-keys` + `qpnp-pon` VERIFIED (116, 114, 115). |
| 12 | **Bluetooth** (WCN3990) | ❌ Chưa có driver QUP UART + HCI runtime chạy trong `kernel-qeaf` (`bt_fw.rs` mới có model đóng gói TLV `0xfc20` và pacing 25 ms, chưa chạy truyền UART thật). `UiSys` trả MAC giả `00:00:00:00:00:00`. | ✅ **Đã mở khóa thành công trên Linux cũ ngày 24/12** (`nova-bt info` `powered=true`, MAC `00:02:5B:60:F5:C9`) sau 4 sửa đổi `btqca.c` (NVM sub-header, pacing, baud 115200, deep sleep) — có lộ trình mẫu để port sang QUP UART bare-metal. |
| 13 | **Wi-Fi** (WCN3990) | ❌ Chưa có driver Wi-Fi bare-metal (`WCSS/ICNSS` → PIL `wlanmdsp.mbn` → QMI WLFW → PCIe/CE/WMI chưa port vào `kernel-qeaf`). Các tính năng Wi-Fi trong UI sẽ không thấy mạng (kèm `fork` helper `-ENOSYS`). | ✅ Linux cũ `wlan0` kết nối WPA2 + DHCP (`192.168.0.7`, SSID `TOTOLINK_A720R`, RSSI −35…−47 dBm) VERIFIED; còn lỗi IPA offload `-14`, WCSS đôi lúc chậm lên (~85 s DHCP), 5 GHz/hotspot chưa kiểm thử. |
| 14 | **Rung** (Vibrator) | ❌ **Stub — chưa rung thật:** `UiSys::write` có nhánh nhận `vibrator/{activate,duration}` trả `data.len()` nhưng không ghi thanh ghi PMIC LDO; đồng thờ i file này vắng trong `read` và `dir_children` nên `openat` thực tế bị `-ENOENT`. | ✅ Linux cũ VERIFIED qua `QPNP vibrator LDO` (`/sys/class/leds/vibrator/{duration,activate}`). |
| 15 | **Âm thanh** (ADSP, WCD937x, TAS2563, mic) | ❌ Chưa có driver âm thanh bare-metal (cần PIL ADSP, APR/SLIMBus/SoundWire WCD937x, MI2S/TDM TAS2563). | ✅ Trên Linux cũ đã đo chạy thật: **loa ngoài TAS2563** phát rõ TTS (18/12), **tai nghe WCD937x** PCM `RUNNING`, **micro WCD937x** thu âm nhận dạng đúng tiếng Việt qua Whisper; còn thiếu nạp ACDB calibration đầy đủ. |
| 16 | **Camera** (IMX586 + flash LED) | ❌ Chưa có driver camera / CAMSS / CSIPHY / CSID bare-metal; flash LED chưa nối (xem mục 10). | ⚠️ Linux cũ: node Spectra/ISP/6 sensor/actuator/flash/eeprom có đủ, nhưng **chụp camera trong máy vẫn kẹt CSID RX** (`UNMAPPED_VC_DT`, `STREAM_UNDERFLOW` dù test pattern và 256 tổ hợp VC/DT; cần vendor CSIPHY v2.0 calibration + blob IMX586 Chromatix từ vendor partition). Flash LED camera Linux cũ VERIFIED. |
| 17 | **Chế độ ngủ sâu** | ❌ Chưa có suspend/deep-sleep. `FBIOBLANK` chỉ giảm/tắt WLED backlight; CPU vẫn chạy vòng lặp và phải pet APSS watchdog liên tục (chưa có RPMh idle power collapse). | ⚠️ Linux cũ suspend từng `success=0, fail=10` (`last_failed_dev=a600000.ssusb`, `-16` do unbind UDC ghi 0 byte; mã sửa đã có nhưng lúc audit chưa flash kiểm chứng lại). |
| 18 | **GPS** (GNSS) | ❌ Chưa có. | ❌ Linux cũ cũng **MISSING** (`# CONFIG_GNSS is not set`, cần lấy NMEA/QMI LOC từ modem MPSS). Có parser NMEA 0183 trong `drv-gnss` (`no_std`, pass test), chỉ thiếu đường dẫn dữ liệu modem. |
| 19 | **Hồng ngoại** (IR blaster) | ❌ Chưa có driver IR SPI/GPIO trên `kernel-qeaf`. | ⚠️ Linux cũ PARTIAL/thiếu: DT có `spi0` master nhưng không xuất `/dev/lirc*` hay `/sys/class/rc` (HAL `infrared` = `DEFERRED`). Có encoder NEC/RC5/Samsung trong `drv-ir` (pass test). |
| 20 | **Giắc cắm tai nghe** (3,5 mm) | ❌ Chưa có driver phát hiện cắm/rút jack MBHC và route WCD937x trên `kernel-qeaf` (UI cũng chưa có thiết bị input jack). | ⚠️ Phát âm ra tai nghe WCD937x đã nghe thật được trên Linux cũ; nhận diện cắm/rút tự động và mic trên jack chưa có biên bản kiểm thử riêng đầy đủ. |
| 21 | **Cuộc gọi, SMS và dữ liệu** (Modem/LTE/SIM) | ❌ Chưa có driver modem GLINK/QRTR/SMEM/IPA và stack voice/WMS/DMS trên `kernel-qeaf`. | ❌ Linux cũ cũng **MISSING** stack sử dụng: modem MPSS boot phục vụ Wi-Fi, QMI UIM trả `result=0` nhưng chưa giải mã trạng thái SIM, chưa có rild/ModemManager, `CONFIG_RMNET_DATA` tắt. Có model QMI TLV + PDU SMS GSM7/UCS2/UDH trong `drv-telephony` (pass test). |
| 22 | **Tần số CPU** (cpufreq) | ⚠️ Đang chạy tần số mặc định ABL để lại trên **1 nhân**; chưa có driver GCC/RPMh cpufreq đổi tần số và chưa bật SMP 8 nhân. Số `2208000` kHz trong sysfs là giả lập cứng. | ✅ Linux cũ cpufreq 2 policy (`policy0` CPU0–5, `policy6` CPU6–7), governor `schedutil` VERIFIED; model OPP/thermal `drv-cpufreq` đã có. |
| 23 | **Dấu vân tay** (FPC1020) | ❌ Chưa có driver SPI/GPIO/TEE cho cảm biến vân tay trên `kernel-qeaf`. | ⚠️ Linux cũ: cmdline `androidboot.fpsensor=fpc` xác nhận phần cứng **FPC** (DT khai báo kèm Goodix); driver `fpc1020` tồn tại trong kernel nhưng không tạo `/dev/fpc1020`, chưa có TEE/HAL mở khóa (chỉ `DEGRADED` do platform driver tồn tại). Có crate model `drv-fingerprint`. |
| 24 | **Đài FM** | ❌ Chưa có driver FM trên `kernel-qeaf`. | ❌ Linux cũ cũng chưa dùng được: đối chiếu HAL 27 tính năng ghi `fm-radio` = **`FAILED` (thiếu device node/daemon FM)**. Có model `drv-wireless::fm` chưa nối phần cứng. |

## 2. Tài nguyên driver Rust tái sử dụng đã kiểm thử

- Chạy kiểm thử ngày 27/12 tại `tools/drives-rs`:
  - `cargo test --workspace` (19 crate `no_std`: `drv-power`, `drv-sensors`, `drv-cpufreq`, `drv-gnss`, `drv-telephony`, `drv-ir`, `drv-fingerprint`, `drv-audio`, `drv-camera`, `drv-gpu`, `drv-wireless`, `drv-storage`, ...): **304 passed, 0 failed**.
  - Host test `kernel-qeaf` (`cargo test --lib`): **52 passed, 0 failed**.
- Lưu ý: các crate `no_std` trong `tools/drives-rs` chủ yếu là **model giao thức / thuật toán thuần** (OCV/coulomb pin, JEITA nhiệt/sạc, NMEA, SMS PDU, IR NEC/RC5/Samsung, QMI TLV, TLV nạp BT, OPP cpufreq, derate đèn flash), chưa tự truy cập thanh ghi — khi port vào `kernel-qeaf` cần viết lớp HAL ghi/đọc SPMI, I2C (GENI), UART (QUP/HS-UART), GPIO TLMM hoặc DMA/MMIO thực tế.

## 3. Hướng xử lý ưu tiên cho các khoảng trống bare-metal

1. **Thay số giả lập bằng số đo SPMI thật & sửa stub UI (rủi ro thấp, dựa trên lớp SPMI/WLED đã chạy `ok=true`):**
   - Đọc thanh ghi fuel gauge/charger/ADC qua SPMI + dùng thuật toán `drv-power` thay `capacity=78` và điện áp/dòng/nhiệt độ cứng; ghi rõ cờ lỗi khi đọc lỗi thay vì trả 0.
   - `KeyPoller`: log mã trạng thái/lỗi SPMI thô (`rt_err`, `vu_err`) và kiểm chứng bằng cú bấm phím thật (đảm bảo lệnh thoát recovery giữ VolUp+VolDown 3 s luôn đáng tin).
   - Xuất đầy đủ node file `read`/`dir_children` đồng bộ với `write` và ghi thanh ghi thật cho **rung (vibrator LDO)** và **đèn pin WLED (`led:torch_*` / `led:switch_*`)**.
   - Sửa `/proc/meminfo` lấy từ bộ nhớ pool thật, báo đúng số CPU online thật (hoặc bật SMP sau), bổ sung `/sys/class/thermal` từ thanh ghi nhiệt PMIC/TSENS nếu cần.
2. **Hỗ trợ tiến trình con cho `nova-shell` (`clone`/`fork` NR 220/435 + `execve`):** để `popen`/`system()` chạy helper nền và chạm mở ứng dụng (`shell_launch` → `run.sh`) khởi chạy được tiến trình app con.
3. **Port các driver lớn còn thiếu sang bare-metal (có mẫu tham chiếu chạy thật trên Linux cũ):**
   - Bluetooth WCN3990 qua QUP UART + TLV firmware (`crbtfw21.tlv`/`crnv21.bin`, lộ trình 4 sửa lỗi đã chạy `powered=true` trên Linux cũ).
   - USB gadget RNDIS/ACM kèm chế độ UI (để vừa chạy UI vừa đọc log qua SSH/RNDIS mà không phải reset về recovery).
   - Lưu trữ bền vững trên eMMC qua `qeaf-ixfs` (đã có crate hệ tệp) thay RAMFS cho `/opt/state`, `/opt/apps`.
   - Các nhóm phụ thuộc chuỗi PIL/subsystem + firmware vendor (Wi-Fi WCN3990 WCSS, âm thanh ADSP/WCD937x/TAS2563, modem/gọi-SMS-data/GNSS) hoặc phụ thuộc hiệu chuẩn vendor (camera CSIPHY/IMX586 blob) cần roadmap riêng nhiều giai đoạn.

## 4. Ràng buộc bảo toàn dự án

- `tools/shell` và `tools/ui-kit` **không bị sửa** (chỉ đọc để đối chiếu ABI/cơ chế). Nhị phân `/usr/bin/nova-shell` đóng gói trong `.ui_assets` **byte-identical** bản prebuilt gốc (8.937.416 B).
- Chỉ nạp phân vùng `boot` (`/dev/mmcblk0p76`) sau khi có xác nhận từng lần của ngường dùng; không đụng `xbl`, `abl`, `vbmeta`, `modem`, `persist` hay `p77`; `misc` (`p50`) BCB luôn được clear và kiểm tra 2048 byte zero.
