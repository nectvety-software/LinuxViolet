#!/usr/bin/env python3
"""Extract boot artifacts from a LineageOS OTA zip and parse Android boot header v2."""
import os
import struct
import zipfile

OTA = "/mnt/d/os-system/romwork/lineageos/lineage-23.2-20261202-nightly-violet-signed.zip"
OUT = "/root/build/violet-ota"
os.makedirs(OUT, exist_ok=True)

z = zipfile.ZipFile(OTA)
names = [i.filename for i in z.infolist() if i.filename.endswith((".img", ".elf", ".mbn"))]
print("images in zip:")
for n in names:
    print(" ", n, z.getinfo(n).file_size)

for want in ("boot.img", "dtbo.img", "vbmeta.img"):
    if want in names:
        open(f"{OUT}/{want}", "wb").write(z.read(want))
        print("extracted", want)


def parse(path):
    d = open(path, "rb").read(4096)
    print(f"\n{path}: magic={d[:8]}")
    if d[:8] != b"ANDROID!":
        return
    (ksize, kaddr, rsize, raddr, ssize, saddr, tags, page,
     hver, osver) = struct.unpack_from("<10I", d, 8)
    name = d[48:64].rstrip(b"\0")
    cmdline = d[64:64 + 512].rstrip(b"\0")
    extra = d[608:608 + 1024].rstrip(b"\0")
    rec_dtbo_size, = struct.unpack_from("<I", d, 1632)
    rec_dtbo_off, = struct.unpack_from("<Q", d, 1636)
    hsize, dsize = struct.unpack_from("<2I", d, 1644)
    daddr, = struct.unpack_from("<Q", d, 1652)
    total = page + ((ksize + page - 1) // page) * page
    print(f" header_version={hver} page={page} osver={osver:#x} name={name}")
    print(f" kernel size={ksize} addr={kaddr:#x}")
    print(f" ramdisk size={rsize} addr={raddr:#x}")
    print(f" second size={ssize} addr={saddr:#x} tags={tags:#x}")
    print(f" dtb size={dsize} addr={daddr:#x} (header_size={hsize})")
    print(f" recovery_dtbo size={rec_dtbo_size} off={rec_dtbo_off}")
    print(f" cmdline={cmdline.decode(errors='replace')}")
    x = extra.decode(errors='replace')
    print(f" extra_cmdline={x[:300]}")


parse(f"{OUT}/boot.img")
