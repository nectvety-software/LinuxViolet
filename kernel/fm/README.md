# FM radio driver for WCN3990 (violet) — kernel-side sources

These files document the kernel changes that add FM radio (`/dev/radio0`) to
the NovaLinux violet kernel. The kernel source tree itself lives at
`/root/lineageos-src/kernel/xiaomi/sm6150` (outside this repository).

- `qca-fm.c` — new V4L2 radio driver (also copied to
  `drivers/media/radio/qca-fm.c` in the kernel tree).
- `kernel-fm.patch` — diff for `drivers/bluetooth/hci_qca.c` (FM-HCI
  multiplexer: 0x14 RX demux + `qca_fm_hci_send`), plus
  `drivers/media/radio/Kconfig` (`RADIO_QCA_FM`) and
  `drivers/media/radio/Makefile`. The hci_qca hunk includes the earlier
  `oper_speed = 0` change already present in the tree.

Config: `CONFIG_RADIO_QCA_FM=y` is in `kernel/novalinux.config`; the rest of
the config (`CONFIG_BT_HCIUART_QCA=y`, `CONFIG_VIDEO_DEV=y`,
`CONFIG_VIDEO_V4L2=y`) is already there.

Build: `bash build/build_kernel.sh` then `bash build/make_rootfs.sh` and
`bash build/build_boot.sh` (note: remove/hide `usr/bin/nova-browser` from
`/root/build/rootfs` and repack the initramfs if the boot image would exceed
~49 MB, as was done for `out/boot-novalinux-fm.img`). Boot pre-loader
`tools/bt/qca-fwload.c` loads the WCN3990 RAM patch + NVM before `btattach`;
see `docs/fm-radio.md` for the protocol and verification notes.
