# Bluetooth defconfig - WCN3990 / violet (SM6150)

Hai nhánh cấu hình hoàn toàn khác nhau. Chọn theo kernel bạn đang dùng:
mainline (postmarketOS, QeafdropOs thuần) hoặc downstream CAF (repo này).

## Nhánh A - Linux mainline

Driver: `hci_qca` + `btqca` qua **serdev** trên `qcom_geni_serial`.

```ini
CONFIG_SERIAL_QCOM_GENI=y
CONFIG_SERIAL_QCOM_GENI_CONSOLE=y
CONFIG_SERIAL_DEV_BUS=y
CONFIG_SERIAL_DEV_CTRL_TTYPORT=y
CONFIG_BT=y
CONFIG_BT_BREDR=y
CONFIG_BT_LE=y
CONFIG_BT_HCIUART=m
CONFIG_BT_HCIUART_SERDEV=y
CONFIG_BT_HCIUART_QCA=y
CONFIG_BT_QCA=m
CONFIG_BT_HIDP=y
CONFIG_UHID=y
CONFIG_RFKILL=y
CONFIG_RFKILL_INPUT=y
# tùy chọn: giao diện BlueZ userspace
CONFIG_BT_HCIVHCI=m
CONFIG_BT_RFCOMM=m
CONFIG_BT_BNEP=m
```

DT: node `compatible = "qcom,wcn3990-bt"` nằm **trong** node UART
(xem `tools/bt/hal/dts/sm6150-violet-bt.dtsi`), kèm
`vddio/vddxo/vddrf/vddch0-supply` và `max-speed`.

## Nhánh B - Downstream CAF 4.14 (kernel của repo này)

Driver: `btpower` (`bluetooth-power.c`) + `hci_uart` line-discipline trên
`/dev/ttyHS0` (userspace `btattach`), `btqca` tải firmware WCN3990.

```ini
CONFIG_SERIAL_MSM_GENI=y
CONFIG_SERIAL_DEV_BUS=y
CONFIG_BT=y
CONFIG_BT_BREDR=y
CONFIG_BT_LE=y
CONFIG_BT_HCIUART=y
CONFIG_BT_HCIUART_SERDEV=y
CONFIG_BT_HCIUART_QCA=y
CONFIG_BT_QCA=y
CONFIG_BT_HIDP=y
CONFIG_UHID=y
CONFIG_RFKILL=y
CONFIG_BTFM_SLIM=y
CONFIG_BTFM_SLIM_WCN3990=y
```

DT: `bt_wcn3990` node dưới `/soc` (như DTB stock): `compatible = "qca,wcn3990"`,
các supply `qca,bt-vdd-core/ldo/pa-supply`, nếu thiếu reset GPIO thì chip giữ
trạng thái UART giữa các lần reboot (xem `docs/bluetooth.md`).

## Kiểm tra

```sh
# trên máy
ls /sys/class/bluetooth/          # hci0
cat /sys/class/rfkill/*/type      # bluetooth
dmesg | grep -iE 'hci0|qca|bluetooth'
/usr/bin/bt_diag status
```
