#!/bin/sh
# NovaLinux Wi-Fi bring-up: QRTR stack, modem PIL boot, WLFW BDF/cal,
# qcacld load, then wpa_supplicant on wlan0.
LOG=/tmp/wifi-up.log
exec >>$LOG 2>&1
echo "== wifi-up start $(date 2>/dev/null)"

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

# saved networks reconnect on their own: wait, then renew the lease
i=0
S=""
while [ $i -lt 20 ]; do
	S=$(wpa_cli -i wlan0 status 2>/dev/null | sed -n 's/^wpa_state=//p')
	[ "$S" = COMPLETED ] && break
	sleep 1
	i=$((i+1))
done
if [ "$S" = COMPLETED ]; then
	udhcpc -i wlan0 -n -q -t 12 -T 1
	echo "udhcpc rc=$?"
fi
echo "== wifi-up done"
