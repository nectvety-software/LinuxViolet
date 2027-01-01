#!/bin/sh
# NovaLinux sensor bring-up for Xiaomi violet (SM6150, SSC on ADSP sensor_pd).
#
# ADSP sensor_pd hosts the SNS QMI service (400), but it only loads sensor
# drivers and reads /mnt/vendor/persist/sensors/registry when a FastRPC
# default listener is attached on the AP side:
#   /vendor/bin/adsprpcd sensorspd -> libadsp_default_listener.so
# The listener also requires:
#   - /dev/adsprpc-smd* nodes inside the /opt/ssc chroot
#   - persist mounted rw (sns_registry writes files)
# Physical sensor streams are then published by nova-sensord into
# /opt/state/sensors/* and /opt/state/rotation_req (applied by nova-shell).

LOCK=/run/sensor-start.lock
PIDFILE=/run/sensor-start.pid
if ! mkdir "$LOCK" 2>/dev/null; then
    old=$(cat "$PIDFILE" 2>/dev/null)
    if [ -n "$old" ] && kill -0 "$old" 2>/dev/null; then
        exit 0
    fi
    rm -rf "$LOCK"
    mkdir "$LOCK" 2>/dev/null || exit 0
fi
echo $$ > "$PIDFILE"
trap 'rm -rf "$LOCK"' EXIT

mkdir -p /opt/state /opt/persist /opt/ssc/dev \
    /opt/ssc/persist /opt/ssc/mnt/vendor/persist/sensors

# FastRPC char devices must exist inside the /opt/ssc chroot; without them
# libadsprpc remote_handle_open() fails with ENOENT and adsprpcd loops.
setup_adsprpc_node() {
    name="$1"; minor="$2"
    node="/opt/ssc/dev/$name"
    [ -c "$node" ] && return 0
    rm -f "$node"
    if ! mknod -m 666 "$node" c 486 "$minor" 2>/dev/null; then
        # Fallback: mirror the devtmpfs node from the host
        [ -e "/dev/$name" ] || return 0
        touch "$node" 2>/dev/null
        mount --bind "/dev/$name" "$node" 2>/dev/null || rm -f "$node"
    fi
}
setup_adsprpc_node adsprpc-smd 0
setup_adsprpc_node adsprpc-smd-secure 1

# FastRPC rpcmem (libadsprpc) opens /dev/ion; without it rpcmem_init fails.
if [ ! -c /opt/ssc/dev/ion ]; then
    iminor=$(awk '$2=="ion"{print $1}' /proc/misc 2>/dev/null | head -1)
    [ -n "$iminor" ] && mknod -m 666 /opt/ssc/dev/ion c 10 "$iminor" 2>/dev/null
fi
# Minimal /dev nodes bionic/libc helpers may open inside the chroot.
for spec in "null 1 3" "zero 1 5" "full 1 7" "random 1 8" "urandom 1 9" "ptmx 5 2"; do
    set -- $spec
    [ -c "/opt/ssc/dev/$1" ] || mknod -m 666 "/opt/ssc/dev/$1" c "$2" "$3" 2>/dev/null
done

# QRTR name service (with NEW_LOOKUP terminator fix) is shared with Wi-Fi.
if ! pidof qrtr-ns >/dev/null 2>&1; then
    /usr/bin/qrtr-ns >>/tmp/qrtr-ns.log 2>&1 &
    sleep 1
fi

# Request ADSP boot in case sensors start before wifi-up.
[ -w /sys/kernel/boot_adsp/boot ] && echo 1 > /sys/kernel/boot_adsp/boot 2>/dev/null

# Persist rw so ADSP sns_registry can read AND write its JSON registry.
if ! grep -q ' /opt/persist ' /proc/mounts; then
    PPN=$(/usr/bin/gptnames 2>/dev/null | sed -n 's/^persist \([0-9][0-9]*\) .*/\1/p' | head -1)
    [ -n "$PPN" ] && mount -o rw /dev/mmcblk0p"$PPN" /opt/persist 2>/dev/null
fi
mount -o remount,rw /opt/persist 2>/dev/null
if ! grep -q ' /opt/ssc/mnt/vendor/persist/sensors ' /proc/mounts; then
    mount --bind /opt/persist/sensors /opt/ssc/mnt/vendor/persist/sensors 2>/dev/null
fi
mount -o remount,bind,rw /opt/ssc/mnt/vendor/persist/sensors 2>/dev/null
if ! grep -q ' /opt/ssc/persist ' /proc/mounts; then
    mount --bind /opt/persist /opt/ssc/persist 2>/dev/null
fi

# Default FastRPC listener for sensorspd (file access for ADSP sensor_pd).
# Keep exactly one instance alive; re-launch only if none is running.
(
    while true; do
        found=0
        for c in /proc/[0-9]*/cmdline; do
            if tr '\0' ' ' 2>/dev/null < "$c" | grep -q 'adsprpcd sensorspd'; then
                found=1
                break
            fi
        done
        if [ "$found" = 0 ]; then
            setup_adsprpc_node adsprpc-smd 0
            setup_adsprpc_node adsprpc-smd-secure 1
            LD_LIBRARY_PATH=/vendor/lib64:/system/lib64:/apex/com.android.runtime/lib64/bionic \
                chroot /opt/ssc \
                /system/bin/linker64 /vendor/bin/adsprpcd sensorspd \
                >>/tmp/adsprpcd_sensors.log 2>&1 &
        fi
        sleep 5
    done
) &

# Give sensor_pd a few seconds to load registry and register SUIDs, then run
# the native SSC QMI daemon that feeds /opt/state/sensors/* and rotation_req.
(
    sleep 8
    while true; do
        /usr/bin/nova-sensord daemon 20 >>/tmp/nova-sensord.log 2>&1
        sleep 3
    done
) &

wait
