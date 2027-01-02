from pathlib import Path
p=Path("/mnt/d/os-system/LinuxViolet/rootfs-overlay/init")
s=p.read_text()
anchor="# BlueALSA: A2DP source for music over BT."
block="""# FM-HCI V4L2 broker: this is a no-op on kernels without qca-fm.
# It never changes mixer controls; audio route activation is deferred until
# the app has successfully opened and tuned /dev/radio0.
if [ -x /usr/bin/nova-fm-service ]; then
    /usr/bin/nova-fm-service >/tmp/nova-fm-service-start.log 2>&1 &
fi

"""
assert s.count(anchor)==1
if "nova-fm-service >/tmp/nova-fm-service-start.log" not in s:
    s=s.replace(anchor,block+anchor)
p.write_text(s)
print("FM init hook inserted:", "nova-fm-service >/tmp/nova-fm-service-start.log" in s)
