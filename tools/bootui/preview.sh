#!/bin/bash
# Render the NovaLinux boot terminal on the host (no DRM/device) to PNG.
#   bash tools/bootui/preview.sh
# Output: out/bootui/boot-loading.png, out/bootui/boot-ready.png
set -euo pipefail
cd "$(dirname "$0")/../.."
mkdir -p out/bootui
gcc -O2 -Wall -Wextra -o out/bootui-preview-bin tools/bootui/nova-boot.c -lm
cat > out/bootui/sample-loading.log <<'EOF'
[INFO] Khởi động NovaLinux cho violet
[INFO] Gắn hệ thống tệp ảo
[INFO] Gắn USB gadget (RNDIS)
[ OK ] Kết nối USB rndis0 · 192.168.42.1
[ OK ] Gắn userdata /opt
[ OK ] Nạp ứng dụng hệ thống
[INFO] Nạp firmware modem
[ OK ] Firmware modem sẵn sàng
[INFO] Khởi động Wi-Fi (QRTR + WLFW)
[INFO] Nạp firmware Bluetooth
[INFO] Khởi động ADSP (âm thanh)
[INFO] Khởi động CDSP (compute DSP)
[ OK ] CDSP sẵn sàng (8300000.qcom,turing)
EOF
cat > out/bootui/sample-ready.log <<'EOF'
[INFO] Khởi động NovaLinux cho violet
[INFO] Gắn hệ thống tệp ảo
[INFO] Gắn USB gadget (RNDIS)
[ OK ] Kết nối USB rndis0 · 192.168.42.1
[ OK ] Gắn userdata /opt
[ OK ] Nạp ứng dụng hệ thống
[ OK ] Firmware modem sẵn sàng
[ OK ] Khởi động ADSP (âm thanh)
[ OK ] CDSP sẵn sàng (8300000.qcom,turing)
[INFO] Kiểm tra kết nối driver/firmware
[ OK ] screen READY drv-display::dsi+panel_nt36672a+wled
[ OK ] touch READY drv-touch::nt36672a
[WARN] gpu DEGRADED drv-gpu::a612
[ OK ] charger READY drv-power::smb5
[ OK ] battery READY drv-power::battery
[ OK ] usb READY drv-usb::dwc3+qusb2
[ OK ] storage READY drv-storage::sdhci-emmc
[FAIL] sensors FAILED drv-sensors::ssc
[WARN] rotation DEGRADED drv-sensors::rotation
[ OK ] flashlight READY drv-power::flash-led
[ OK ] power-key READY drv-power::pon
[ OK ] volume-keys READY drv-power::pon+pm6150l-gpio
[WARN] bluetooth DEGRADED drv-wireless::wcn3990-bt
[WARN] wifi DEGRADED drv-wireless::wcn3990-wifi
[ OK ] haptics READY drv-power::qpnp-vibrator-ldo
[WARN] audio DEGRADED drv-audio::lpass+swr
[WARN] camera DEGRADED drv-camera::cci+csiphy
[ OK ] deep-sleep READY drv-power::rpmh+pdc
[FAIL] gps FAILED drv-gnss::qmi-loc+nmea
[DEF ] infrared DEFERRED drv-ir::lpg-carrier
[WARN] headset DEGRADED drv-audio::mbhc
[WARN] calls DEGRADED drv-telephony::voice
[WARN] sms DEGRADED drv-telephony::sms
[WARN] mobile-data DEGRADED drv-telephony::wds
[ OK ] cpu-frequency READY drv-cpufreq::osm
[WARN] fingerprint DEGRADED drv-fingerprint::tz-hal
[FAIL] fm-radio FAILED drv-wireless::fm
[INFO] Driver/firmware: 12 READY · 11 DEGRADED · 3 FAILED · 1 DEFERRED
[INFO] Kiểm tra firmware thật trên thiết bị
[ OK ] firmware adsp.mdt split image verified (28 segments)
[ OK ] firmware modem.mdt split image verified (28 segments)
[ OK ] firmware cdsp.mdt split image verified (9 segments)
[ OK ] firmware wlanmdsp.mbn elf32 machine=164
[ OK ] firmware bdwlan.bin bdwlan version=0x04040001
[ OK ] firmware tas2563_uCDSP.bin present (raw calibration 28871 bytes)
[ OK ] firmware qca bluetooth present (6 files)
[WARN] firmware a612_zap.mdt missing
[WARN] firmware a612_rgmu.bin missing
[WARN] firmware a630_sqe.fw missing
[WARN] firmware ipa_fws.mdt missing
[WARN] firmware CAMERA_ICP.elf missing
[ OK ] Khởi động giao diện NovaLinux
EOF
./out/bootui-preview-bin --font tools/bootui/fonts/DejaVuSansMono.ttf \
    --fallback-font tools/ui-kit/fonts/Roboto-wd75.ttf \
    --log out/bootui/sample-loading.log \
    --preview out/bootui/boot-loading.ppm \
    --preview-mobile ok --preview-wifi loading --preview-fw loading
./out/bootui-preview-bin --font tools/bootui/fonts/DejaVuSansMono.ttf \
    --fallback-font tools/ui-kit/fonts/Roboto-wd75.ttf \
    --log out/bootui/sample-ready.log \
    --preview out/bootui/boot-ready.ppm \
    --preview-mobile ok --preview-wifi warn --preview-fw ok \
    --preview-ready
for f in out/bootui/boot-loading.ppm out/bootui/boot-ready.ppm; do
    python3 tools/qeaf/ppm2png.py "$f" "${f%.ppm}.png"
done
