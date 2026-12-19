# Porting notes and provenance

This document records where each driver's content comes from, so the port can
be audited. Three categories are used:

* **Literal** - the data/algorithm was copied from a working source in this
  workspace and adapted to Rust.
* **Protocol** - implemented from the published specification (MIPI DSI,
  SDHCI, USB 2.0, SoundWire, Bluetooth HCI, QMI, NMEA 0183, 3GPP 23.040, ...).
* **Reconstructed** - the vendor register map is not present in the
  workspace; the driver logic is complete and the offsets are isolated in a
  `regs` module for on-hardware verification.

## Board data

| Item | Source | Category |
|---|---|---|
| SoC/PMIC addresses, SPMI peripheral map, IRQs | vendor `violet-sm6150.dtb` (parsed), mainline `violet-sm6150.dts` | Literal |
| CPU OPP tables (`qcom,cpufreq-table-0/6`) | vendor DTB `cpucc@18321000` | Literal |
| GPU power levels | vendor DTB `qcom,gpu-pwrlevels` | Literal |
| Panel porches, 1080x2340@60, lane map | mainline `violet-sm6150.dts` + `panel-novatek-nt36672a.c` | Literal |
| WCN3990 rails / GPIO98 | mainline `violet-sm6150.dts`, `sm6150-violet-bt.dtsi` | Literal |
| Flash LED currents, WLED strings, vibrator LDO | vendor DTB nodes | Literal |

## Per-driver provenance

| Driver | Content | Category |
|---|---|---|
| `drv-display::panel` | Shenchao init/deinit command sequence, 80 ms sleep, brightness write | **Literal** port of `shenchao_fhdplus_init_cmds` |
| `drv-display::dsi` | DCS short/long packet encoding, video timing arithmetic, bit/byte clock, D-PHY timing minimums | Protocol (MIPI DSI/D-PHY); controller offsets Reconstructed |
| `drv-display::wled` | OVP-storm mitigation, two-string rule, 12-bit brightness split, thermal policy | Reconstructed register map; policy from the mainline bring-up notes |
| `drv-display::lcdb` | Bias enable ordering before panel power-on | Reconstructed |
| `drv-touch` | I2C windows (0x01 data / 0x62 hw), reset sequencing, bootloader/page firmware update, point layout | Protocol + vendor DT notes; report layout configurable |
| `drv-gpu` | PM4 type-7 packets, CP ring wrap, HFI queue indices, bring-up order | Protocol; GPU register offsets Reconstructed |
| `drv-cpufreq` | OPP tables, cluster topology, OSM domains, thermal step-down policy | OPP Literal; OSM offsets Reconstructed |
| `drv-power::spmi` | Command byte, parity, register framing | Protocol (SPMI spec) |
| `drv-power::charger` | Thermal mitigation table, auto-recharge SOC, JEITA policy, APSD types | Mitigation table Literal; register map Reconstructed |
| `drv-power::battery` | OCV interpolation, coulomb counting with remainder, full/ageing rules | New model, OCV curve replaceable by the vendor table |
| `drv-power::gauge` | VADC5 reference (1.875 V), 15-bit conversion, VBAT divider | Formula from the ADC5 datasheet defaults; channel numbers Literal |
| `drv-power::keys` | IMEM/PON restart reasons, key sources, debounce/long-press | Magic values Literal; PON offsets Reconstructed |
| `drv-power::vibrator` | 2.8 V LDO, amplitude mapping, effects | LDO voltage Literal; drive registers Reconstructed |
| `drv-power::sleep` | RPMh command encoding, PDC layout, suspend policy | Policy new; encodings documented for verification |
| `drv-usb` | DWC3 registers/commands, gadget state machine, descriptors, QUSB2 tuning | Protocol (USB 2.0/DWC3); PHY tuning Reconstructed |
| `drv-storage` | SDHCI registers, clock divider, command path, eMMC init, CID/CSD/EXT_CSD, ADMA2 | Protocol (SDHCI/eMMC) |
| `drv-wireless::bt` | H4 framing, HCI events, TLV download, baud change | Protocol (HCI)
| `drv-wireless::wifi` | Rail sequencing, MSA handshake state machine | Rails Literal; WLFW message flow from the documented bring-up
| `drv-wireless::fm` | Bands, snapping, tune/seek/mute/RDS ordering, frame format | Protocol
| `drv-audio::soundwire` | Frame geometry, banked registers, enumeration | Protocol (SoundWire 1.x)
| `drv-audio::wcd9375` | Headphones and handset mixer paths, MBHC thresholds and debounce | **Literal** mixer paths from `mixer_paths_idp.xml`; MBHC fallback thresholds documented
| `drv-audio::tas2563` | I2C init order, PLL divider, protection checks | Divider maths new; register map Reconstructed |
| `drv-audio::lpass` | Macro addresses, AFE port ids (16/18/22), MI2S validation | Addresses/ids Literal; macro offsets Reconstructed |
| `drv-camera` | CCI queue words, CSI settle count, sensor probe | Protocol-ish; CCI encoding Reconstructed |
| `drv-gnss` | NMEA validation, field parsing, coordinate conversion, fix assembly | Protocol (NMEA 0183)
| `drv-telephony` | SMS DELIVER/SUBMIT decode/encode, GSM 7-bit alphabet + packing, UCS2, timestamps; call state machine; modem bring-up | Protocol (3GPP 23.038/23.040, USB/QMI)
| `drv-fingerprint` | AP/TrustZone split, SPI mailbox, enrol/verify state; GPIO 93/101 | GPIOs Literal; TEE command ids Reconstructed |
| `drv-ir` | NEC timings and decoder, RC5 Manchester, Samsung leader, 38 kHz carrier | Protocol (consumer IR)
| `drv-fw` | ELF headers, MDT segment convention, `.bNN` naming, zero-fill | **Literal** - verified against the real `adsp.mdt`
| `drv-hal` | 27-feature registry and boot order | New integration layer |

## What "Reconstructed" means in practice

For blocks like the SMB5 charger, WLED, LCDB, PMIC vibrator and OSM, the
vendor kernel sources are not part of this workspace, so exact register
offsets cannot be copied. Those drivers keep:

* the full control logic, state machines and policies (which are testable),
* a single documented `regs` module with the offsets used,
* unit tests against fake SPMI/MMIO memories.

On hardware, only that register map needs to be checked against the vendor
headers - the surrounding code does not change.

## What is deliberately not claimed

* No driver here has been run on a physical phone in this session.
* Secure-world operations (TrustZone auth for modem/GPU/ADSP, fingerprint
  matching, keymaster) are modelled as interfaces the boot chain provides.
* Firmware blobs are not redistributed: the drivers load them from the stock
  partitions at runtime (`drv_fw::manifest`).
