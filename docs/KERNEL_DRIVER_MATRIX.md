# KERNEL DRIVER MATRIX — violet

Nguồn: `.config` thật của bản build
`/root/build/violet-kernel/.config` (2026-12-15, 1733 `=y`, 2 `=m`), kernel
`4.14.357-openela` từ `/root/lineageos-src/kernel/xiaomi/sm6150`, đối chiếu
runtime trên máy ngày 2026-12-16. Repo chỉ chứa fragment
`kernel/novalinux.config`; cấu hình đầy đủ nằm ngoài repo.

Cột **Bind**: `Y` = thiết bị/node xuất hiện lúc runtime; `N` = không; `-` =
không áp dụng.

| Subsystem | Driver / CONFIG (đã kiểm trong .config) | Built | Bind | Trạng thái | Bằng chứng |
|---|---|---|---|---|---|
| SoC/board | `CONFIG_MACH_XIAOMI=y`, `CONFIG_MACH_XIAOMI_SM6150=y`, `CONFIG_MACH_XIAOMI_VIOLET=y` | y | Y | VERIFIED | `/proc/device-tree/model` = `VIOLET` |
| CPU freq | vendor cpufreq + `schedutil` | y | Y | VERIFIED | `policy0`, `policy6`; 300–2016 MHz |
| CPU idle | vendor LPM | y | Y | VERIFIED | cmdline `lpm_levels.sleep_disabled=1` (giới hạn suspend) |
| RPMh/regulators/clocks | `CONFIG_QTI_RPMH_API`, `CONFIG_REGULATOR_RPMH`, `CONFIG_COMMON_CLK_QCOM` | y | Y | VERIFIED | regulator/clock driver phục vụ toàn board |
| DRM/KMS | `CONFIG_DRM_MSM=y`, `CONFIG_DRM_MSM_DSI_STAGING=y` | y | Y | VERIFIED | 1080×2340, page flip ok |
| Display panel | DSI panel DTSI (NT36672A Shenchao, FT8719 Tianma, ...) | y | Y | VERIFIED | cmdline chọn `dsi_nt36672a_shenchao_vid_display`; 2 connector connected |
| Backlight | `CONFIG_BACKLIGHT_QCOM_SPMI_WLED=y` | y | Y | VERIFIED | `/sys/class/backlight/panel0-backlight` 0–4095 |
| GPU kgsl | `CONFIG_QCOM_KGSL=y`, `CONFIG_QCOM_KGSL_IOMMU=y`, `CONFIG_DEVFREQ_GOV_QCOM_ADRENO_TZ=y` | y | Y | PARTIAL | `kgsl-3d0` = `Adreno612v1`; không có GLES native |
| Touch | `CONFIG_TOUCHSCREEN_NVT_F7B=y`, `CONFIG_TOUCHSCREEN_FTS_F7B=y`, `CONFIG_TOUCHSCREEN_XIAOMI_TOUCHFEATURE=y` | y | Y (NVT) | VERIFIED | event1 `NVTCapacitiveTouchScreen`; FT8719 không bind |
| Key input | `CONFIG_INPUT_KEYBOARD` vendor + gpio-keys | y | Y | VERIFIED | event0 POWER, event2 VOL± |
| WLAN | `CONFIG_QCA_CLD_WLAN=y`, `CONFIG_ICNSS=y`, `CONFIG_ICNSS_QMI=y`, `CONFIG_WCNSS_MEM_PRE_ALLOC=y` | y | Y | VERIFIED | `wlan0` nối WPA2, DHCP; IPA offload lỗi (xem báo cáo) |
| QRTR | `CONFIG_QRTR=y`, `CONFIG_QRTR_SMD=y` | y | Y | VERIFIED | `/dev/subsys_modem`; `qrtr-ns` liệt kê service modem |
| RPMSG/GLINK | `CONFIG_RPMSG_QCOM_GLINK_NATIVE/SMEM=y`, `CONFIG_QCOM_GLINK_PKT=y` | y | Y | VERIFIED | Kênh modem ADSP hoạt động |
| Modem PIL | `CONFIG_MSM_PIL=y`, `CONFIG_MSM_SUBSYSTEM_RESTART=y` | y | Y | PARTIAL | `/dev/subsys_modem`; chưa có dữ liệu LTE |
| IPA | `CONFIG_IPA3=y`, `CONFIG_RMNET_IPA3=y`, `CONFIG_IPA_WDI_UNIFIED_API=y` | y | Y | PARTIAL | IPA WDI header alloc lỗi khi Wi-Fi nối lại |
| RMNET data | `CONFIG_RMNET=y` nhưng `# CONFIG_RMNET_DATA is not set` | y/– | N | MISSING | Không có `rmnet*` netdev |
| Bluetooth | `CONFIG_BT_HCIUART_QCA=y`, `CONFIG_BT_QCA=y`, `CONFIG_BT_HIDP=y` + patch `btqca.c` WCN3990 | y | Y (hci0) | VERIFIED | `QCA setup on UART is completed`; `hci0` powered, quét LE OK; còn thử ghép đôi |
| Audio machine + codec | techpack audio vendor (`wcd937x`), `CONFIG_SND_SOC_TAS2563=y`, `CONFIG_TAS2563_CODEC=y`, `CONFIG_SND_SOC_COMPRESS=y`, `CONFIG_SLIMBUS_MSM_NGD=y` | y | Y | PARTIAL | Card0 `sm6150idpsndcar`; tai nghe chạy; loa/mic chưa |
| ADSP | PIL + `CONFIG_MSM_ADSPRPC=y`, fastrpc sensor PDR trong DT | y | Y | PARTIAL | ADSP ONLINE; card đăng ký |
| Camera | `CONFIG_SPECTRA_CAMERA=y`, `CONFIG_MEDIA_CAMERA_SUPPORT=y`, `CONFIG_MSM_CAMCC_SM6150=y` | y | Y | PARTIAL | video0/1/2 + 27 subdev; capture chưa chạy |
| Camera flash/torch | `CONFIG_LEDS_QPNP_FLASH_V2=y` | y | Y | VERIFIED | `led:torch_*`, `led:flash_*` điều khiển được |
| UVC | `CONFIG_MEDIA_USB_SUPPORT=y`, `CONFIG_USB_VIDEO_CLASS=y` | y | N | IMPLEMENTED | Chưa cắm webcam |
| USB gadget | `CONFIG_USB_GADGET=y`, `CONFIG_USB_CONFIGFS=y`, `F_FS`, `F_MTP`, `F_PTP`, `RNDIS`, `NCM`, `ECM`, `ACM`, `MASS_STORAGE`, `F_UVC`, `F_UAC2`, `F_HID` | y | Y | VERIFIED | UDC `a600000.dwc3` configured; MTP/RNDIS/ACM chạy |
| USB host | `CONFIG_USB_DWC3_DUAL_ROLE=y`, `CONFIG_USB_DWC3_MSM=y`, extcon | y | - | PARTIAL | Chưa đo role switch/OTG |
| eMMC | `CONFIG_MMC_SDHCI_MSM=y` | y | Y | VERIFIED | mmcblk0 116 GB, /opt p87 |
| microSD | cùng SDHCI | y | - | PARTIAL | mmc1 host có, chưa có thẻ |
| Vibration | `CONFIG_LEDS_QPNP_VIBRATOR_LDO=y` | y | Y | VERIFIED | `/sys/class/leds/vibrator` |
| Battery/charger | `CONFIG_POWER_SUPPLY=y`, `CONFIG_SMB1355_SLAVE_CHARGER=y` + qpnp | y | Y | PARTIAL | Charging/USB online; gauge kẹt 2% |
| Thermal | `CONFIG_QCOM_SPMI_TEMP_ALARM=y`, `CONFIG_QTI_QMI_COOLING_DEVICE=y` | y | Y | VERIFIED | Nhiều `thermal_zone*` đọc được |
| RTC | `qcom,qpnp-rtc` | y | Y | PARTIAL | `/dev/rtc0`, since_epoch ~1970 |
| Watchdog | PMIC WDT (không có node userspace) | y | - | PARTIAL | `wdog_bark_irq_handler` trong dmesg |
| Fingerprint | `CONFIG_FINGERPRINT_FPC1020=y`, `CONFIG_FINGERPRINT_GF3208=y`, `CONFIG_INPUT_FINGERPRINT=y` | y | - | PARTIAL | DT có cả FPC/Goodix; cmdline `fpsensor=fpc`; không thấy `/dev/fpc1020` lúc audit, không HAL |
| Sensors | `CONFIG_SENSORS_SSC=y`, `CONFIG_IIO=y` | y | Y (chỉ VADC) | MISSING | IIO chỉ 2 VADC PMIC; không accel/gyro/prox/light |
| NFC | `CONFIG_NFC_NQ=y` nhưng `# CONFIG_NFC is not set` | y/– | N | UNSUPPORTED | Không node NFC |
| GNSS | `# CONFIG_GNSS is not set` | – | N | MISSING | Chỉ `ramdump_memshare_GPS` |
| IR | DT `qcom,spi-msm-codec-slave`; SPI master | y | Y (spi0) | PARTIAL | Không `/dev/lirc*`/`/sys/class/rc` |
| ZRAM | `CONFIG_ZRAM=y`, `CONFIG_ZRAM_WRITEBACK=y` | y | ? | IMPLEMENTED | Có driver; chưa cấu hình swap |
| ION/DMABUF | `CONFIG_ION=y` | y | Y | VERIFIED | Cấp buffer cho DRM/camera/USB |
| Modules | `CONFIG_MODULES=y` nhưng chỉ 2 `=m` | y | - | INFO | Hệ gần như toàn built-in |

## Ghi chú

- Cấu hình trên là **downstream vendor** (`vendor/sdmsteppe-perf_defconfig` +
  `vendor/violet.config` + fragment), không phải defconfig mainline.
- `CONFIG_MODULES=y` không có nghĩa là driver đang tải động: hầu hết là built-in.
- Cột Bind lấy từ `/proc/bus/input/devices`, `/sys/class/*`, `/dev/*` ngày
  2026-12-16; dmesg lúc boot đã bị ring buffer ghi đè nên các kết luận “không
  bind” dựa trên sysfs/devnode, không dựa trên im lặng của dmesg.
