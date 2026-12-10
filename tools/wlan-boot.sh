#!/bin/sh
# NovaLinux Wi-Fi bring-up: WLFW BDF/cal handshake, qcacld load, wpa_supplicant.
LOG=/tmp/wlan-boot.log
exec >>$LOG 2>&1
echo "== wlan-boot start $(date 2>/dev/null)"

# 1. wait for the WLFW QRTR service port (svc 69 = 0x45)
PORT=""
i=0
while [ $i -lt 120 ]; do
	PORT=$(sed -n 's/^server svc=69 inst=1 node=0 port=\([0-9]*\)$/\1/p' /tmp/qrtr-ns.log 2>/dev/null | tail -1)
	[ -n "$PORT" ] && break
	sleep 1
	i=$((i+1))
done
echo "wlfw port: ${PORT:-none}"

# 2. separate WLFW client: download BDF + calibration report to unblock WCSS
if [ -n "$PORT" ]; then
	/usr/bin/wlfwprobe 0 "$PORT" bdf 15 /modem/image/bdwlan.bin 0x4e4f5641
	echo "wlfwprobe rc=$?"
fi

# 3. trigger qcacld load; icnss probes as soon as FW_READY is set
echo ON > /dev/wlan
echo "echo ON rc=$?"

# 4. wait for wlan0 and bring it up (also keeps psoc from idle shutdown)
i=0
while [ ! -e /sys/class/net/wlan0 ] && [ $i -lt 90 ]; do
	sleep 1
	i=$((i+1))
done
ip link set wlan0 up
echo "wlan0 up rc=$?"

# 5. start wpa_supplicant
mkdir -p /var/run/wpa_supplicant
if [ -f /etc/wpa_supplicant.conf ]; then
	wpa_supplicant -B -D nl80211 -i wlan0 -c /etc/wpa_supplicant.conf
	echo "wpa_supplicant rc=$?"
fi
echo "== wlan-boot done"
