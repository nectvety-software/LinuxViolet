# Hardware map

All values were extracted from the device's own sources in this workspace:

* `violet-sm6150.dtb` - the vendor device tree shipped in the OrangeFox tree
  (`QEAFIVELS/.../prebuilt/dtbs`), parsed node by node.
* the LineageOS boot-image DTB (mainline-style display/PCIe/USB nodes).
* `violet-sm6150.dts` - the mainline board file kept in
  `QEAFIVELS/components/mre-os/kernel/patches/violet-display-driver-pack`.
* `lineageos-src/device/xiaomi/{violet,sm6150-common}` - board configuration.

## SoC

| Block | Address |
|---|---|
| GIC distributor / redistributors | `0x17a00000` / `0x17a60000` |
| PDC (wake-up controller) | `0xb220000` |
| TLMM pin controller | `0x03000000` |
| GCC | `0x100000` |
| GPUCC | `0x5090000` |
| DISPCC | `0xaf00000` |
| CAMCC | `0xad00000` |
| CPU OSM (clusters) | `0x18321000`, `0x18323000`, `0x18325800` |
| SPMI PMIC arbiter | `0xc440000` |
| eMMC SDHCI | `0x7c4000` |
| USB2 DWC3 / QUSB2 PHY | `0xa800000` / `0x88e3000` |
| WCN3990 Wi-Fi | `0x18800000` |
| IPA config / registers / GSI | `0x1e00000` / `0x1e40000` / `0x1e04000` |
| Modem (MSS) PIL | `0x4080000` |
| IMEM | `0x146aa000` |
| LPASS | `0x62400000` |
| MDSS / DSI0 / DSI0 PHY | `0xae00000` / `0xae94000` / `0xae94400` |
| Adreno 612 | `0x5000000` |
| Debug UART / touch I2C / amp I2C / BT UART | `0x880000` / `0x884000` / `0xa80000` / `0xa8c000` |
| CCI / CSI PHYs | `0xac4a000` / `0xac65000`.. |

## PMICs

PM6150 (SPMI slave 0 and 1), PM6150L (slaves 4 and 5), all behind the arbiter
at `0xc440000`.  Peripherals (see `drv_soc::pmic`): PON `0x800`, RTC `0x6000`,
ADC `0x3100`, SMB5 charger `0x1000`, fuel gauge `0x4800`, USB PD PHY `0x1700`,
haptics `0x5300`, GPIOs `0xc000`, and on PM6150L: WLED `0xd800`, LCDB `0xec00`,
flash LEDs `0xd300`, LPG PWMs `0xb100`.

## Interrupts (GIC SPI numbers)

| Source | SPI |
|---|---|
| Adreno GPU | 300 |
| Modem watchdog / GLINK / SMP2P | 266 / 449 / 451 |
| IPA / IPA GSI | 311 / 432 |
| SoundWire RX / TX | 138 / 137 |
| WCN3990 CE0..CE11 | 414..425 |

`drv_soc::sm6150::spi_intid()` converts a DT SPI number to the hardware INTID.

## Firmware

From `/vendor/firmware_mnt/image` (the modem partition): `adsp.mdt`, `cdsp.mdt`,
`modem.mdt`, `wlanmdsp.mbn`, `bdwlan.bin`.  From `/vendor/firmware`:
`a612_zap.mdt`, `a612_rgmu.bin`, `a630_sqe.fw`, `tas2563_uCDSP.bin`,
`ipa_fws.mdt`, `CAMERA_ICP.elf`.

The MDT convention (verified against the real `adsp.mdt`: 29 program headers,
`adsp.b00..b27` on disk) is documented in `drv_fw::mdt`.
