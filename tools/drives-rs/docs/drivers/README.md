# Tài liệu từng driver

Mỗi crate có một tài liệu riêng:

- [`drv-core`](drv-core.md) - Nền tảng dùng chung: MMIO, bitfield, bus trait, QMI, spinlock, DMA.
- [`drv-soc`](drv-soc.md) - Dữ liệu nền tảng SM6150 và board Redmi Note 7 Pro (violet).
- [`drv-fw`](drv-fw.md) - Định dạng firmware Qualcomm: ELF, MDT split image, board data WCN3990.
- [`drv-display`](drv-display.md) - Màn hình: DSI host, panel NT36672A, đèn nền WLED, LCD bias.
- [`drv-touch`](drv-touch.md) - Cảm ứng Novatek NT36672A TDDI trên QUP i2c1.
- [`drv-gpu`](drv-gpu.md) - GPU Adreno 612 (A6xx): CP command ring, GMU HFI, bring-up.
- [`drv-cpufreq`](drv-cpufreq.md) - Tần số CPU Kryo 460 qua OSM.
- [`drv-power`](drv-power.md) - Khối nguồn: SPMI, sạc, pin, ADC, phím, rung, đèn pin, ngủ sâu.
- [`drv-usb`](drv-usb.md) - USB peripheral: DWC3 + QUSB2 PHY.
- [`drv-storage`](drv-storage.md) - Bộ nhớ eMMC qua SDHCI (sdhc_1).
- [`drv-sensors`](drv-sensors.md) - Cảm biến qua SSC và xoay màn hình.
- [`drv-wireless`](drv-wireless.md) - WCN3990: Wi-Fi, Bluetooth, FM.
- [`drv-audio`](drv-audio.md) - Âm thanh: SoundWire, WCD9375, TAS2563, LPASS, jack tai nghe.
- [`drv-camera`](drv-camera.md) - Camera: CCI, CSI PHY, sensor, pipeline.
- [`drv-gnss`](drv-gnss.md) - GPS: NMEA 0183 và location service.
- [`drv-telephony`](drv-telephony.md) - Modem, cuộc gọi, SMS và dữ liệu di động.
- [`drv-fingerprint`](drv-fingerprint.md) - Dấu vân tay Goodix/FPC qua SPI + TrustZone.
- [`drv-ir`](drv-ir.md) - Hồng ngoại: NEC, RC5, Samsung và carrier 38 kHz.
- [`drv-hal`](drv-hal.md) - Lắp ráp toàn bộ stack: registry tính năng và thứ tự boot.
