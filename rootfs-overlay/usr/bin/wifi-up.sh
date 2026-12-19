#!/bin/sh
# NovaLinux Wi-Fi bring-up: QRTR stack, modem PIL boot, WLFW BDF/cal,
# qcacld load, then wpa_supplicant on wlan0.
LOG=/tmp/wifi-up.log
exec >>$LOG 2>&1
T0=$(date +%s 2>/dev/null || echo 0)
step() { echo "[$(( $(date +%s 2>/dev/null || echo 0) - T0 ))s] $*"; }
boot_note() {
	echo "$*" >> /run/boot-log 2>/dev/null
	echo "$*" >> /opt/state/boot.log 2>/dev/null
}
step "wifi-up start"

# Single instance: a second run (from the Wi-Fi screen while the boot run
# is still waiting on WLFW) used to interleave into the same log and
# fight over /dev/wlan. Bail out cleanly instead.
PIDF=/run/wifi-up.pid
if [ -f "$PIDF" ] && kill -0 "$(cat "$PIDF" 2>/dev/null)" 2>/dev/null; then
    step "another wifi-up (pid $(cat "$PIDF")) is already running, exiting"
    exit 0
fi
echo $$ > "$PIDF"
trap 'rm -f "$PIDF"' EXIT INT TERM

mkdir -p /dev/disk/by-partlabel
ln -sf /dev/mmcblk0p64 /dev/disk/by-partlabel/modemst1
ln -sf /dev/mmcblk0p65 /dev/disk/by-partlabel/modemst2
ln -sf /dev/mmcblk0p14 /dev/disk/by-partlabel/fsc
ln -sf /dev/mmcblk0p62 /dev/disk/by-partlabel/fsg
ln -sf /dev/uio0 /dev/qcom_rmtfs_uio1 2>/dev/null
ln -sf /modem/image /lib/firmware/image
ln -sf /modem/image/modem_pr /lib/firmware/modem_pr

echo 2559172333 > /sys/module/subsystem_restart/parameters/disable_restart_work 2>/dev/null
echo RELATED > /sys/devices/platform/soc/4080000.qcom,mss/subsys1/restart_level 2>/dev/null
echo RELATED > /sys/devices/platform/soc/62400000.qcom,lpass/subsys0/restart_level 2>/dev/null

/usr/bin/qrtr-ns >/tmp/qrtr-ns.log 2>&1 &
/usr/bin/rmtfs -P -v >/tmp/rmtfs.log 2>&1 &
/usr/bin/tqftpserv -d >/tmp/tqftp.log 2>&1 &
/usr/bin/pd-mapper >/tmp/pd-mapper.log 2>&1 &
sleep 1

# open /dev/subsys_modem to trigger PIL boot; hold the fd for the lifetime
i=0
while [ ! -e /dev/subsys_modem ] && [ $i -lt 30 ]; do
	sleep 1
	i=$((i+1))
done
( exec 3</dev/subsys_modem; exec sleep 999999999 ) &

# wait for the WLFW QRTR service (svc 69 = 0x45)
PORT=""
i=0
while [ $i -lt 120 ]; do
	PORT=$(sed -n 's/^server svc=69 inst=1 node=0 port=\([0-9]*\)$/\1/p' /tmp/qrtr-ns.log 2>/dev/null | tail -1)
	[ -n "$PORT" ] && break
	sleep 1
	i=$((i+1))
done
echo "wlfw port: ${PORT:-none}"
step "wlfw port ${PORT:-none}"

# separate WLFW client: BDF download + calibration report unblocks WCSS
if [ -n "$PORT" ]; then
	/usr/bin/wlfwprobe 0 "$PORT" bdf 15 /modem/image/bdwlan.bin 0x4e4f5641
	echo "wlfwprobe rc=$?"
fi

# load qcacld; icnss probes as soon as FW_READY is set
echo ON > /dev/wlan
echo "echo ON rc=$?"

i=0
while [ ! -e /sys/class/net/wlan0 ] && [ $i -lt 120 ]; do
	sleep 1
	i=$((i+1))
done
if [ ! -e /sys/class/net/wlan0 ]; then
	# The qcacld load can fail with EINVAL when FW_READY races; retry the
	# trigger instead of staying offline until the user opens Wi-Fi.
	for r in 1 2 3; do
		echo ON > /dev/wlan 2>/dev/null
		j=0
		while [ ! -e /sys/class/net/wlan0 ] && [ $j -lt 20 ]; do
			sleep 1
			j=$((j+1))
		done
		[ -e /sys/class/net/wlan0 ] && break
	done
fi
step "wlan0 present after ${i}s"
if [ -e /sys/class/net/wlan0 ]; then
	echo ok > /run/boot-st.wifi 2>/dev/null
	boot_note "[ OK ] wifi READY drv-wireless::wcn3990-wifi"
else
	echo warn > /run/boot-st.wifi 2>/dev/null
	boot_note "[FAIL] wifi FAILED drv-wireless::wcn3990-wifi"
fi
ip link set wlan0 up
echo "wlan0 up rc=$?"

mkdir -p /var/run/wpa_supplicant
CONF=/etc/wpa_supplicant.conf
if [ -d /opt ]; then
	mkdir -p /opt/wifi
	if [ ! -f /opt/wifi/wpa_supplicant.conf ] && [ -f "$CONF" ]; then
		cp "$CONF" /opt/wifi/wpa_supplicant.conf 2>/dev/null
	fi
	[ -f /opt/wifi/wpa_supplicant.conf ] && \
		CONF=/opt/wifi/wpa_supplicant.conf
fi
if [ -e "$CONF" ]; then
	wpa_supplicant -B -D nl80211 -i wlan0 -c "$CONF"
	echo "wpa_supplicant rc=$? conf=$CONF"
fi

# Saved networks reconnect on their own. Keep retrying: association can take
# longer than the old 20 s and a failed dhcp must not leave the phone
# unconnected until the user opens the Wi-Fi screen.
i=0
S=""
while [ $i -lt 90 ]; do
	S=$(wpa_cli -i wlan0 status 2>/dev/null | sed -n 's/^wpa_state=//p')
	if [ "$S" = COMPLETED ]; then
		if udhcpc -i wlan0 -n -q -t 5 -T 1; then
			echo "udhcpc ok"
			# network time once the link has an address
			[ -x /usr/bin/time-sync ] && sh /usr/bin/time-sync >/dev/null 2>&1 &
			[ -x /usr/bin/weather-sync ] && sh /usr/bin/weather-sync >/dev/null 2>&1 &
			break
		fi
		echo "udhcpc retry"
	fi
	sleep 1
	i=$((i+1))
done
step "wifi state ${S:-none} after ${i}s"
echo "== wifi-up done"
