#!/usr/bin/env python3
"""Pack the QEAF stage-2 initramfs (newc cpio + LZMA) and boot.img offline.

The stage-2 bootloader reads `kernel.bin` and `MANIFEST.SHA256` from this
initramfs, verifies the SHA-256 and the ARM64 Image header, then jumps to
kernel-qeaf with x0=DTB and x1=BootInfo*.

No flashing is performed; use `build_native_boot.sh` verification output.
"""
import argparse
import hashlib
import lzma
import os
import struct
import subprocess
import sys


def cpio_entry(name: str, data: bytes, ino: int = 1) -> bytes:
    name_b = name.encode("utf-8") + b"\0"
    hdr = (
        b"070701"
        + f"{ino:08X}".encode()          # ino
        + b"00000000"                    # uid
        + b"00000000"                    # gid
        + b"00000001"                    # nlink
        + b"000081A4"                    # mode 0100644
        + b"00000000"                    # mtime
        + f"{len(data):08X}".encode()    # filesize
        + b"00000000"                    # devmajor
        + b"00000000"                    # devminor
        + b"00000000"                    # rdevmajor
        + b"00000000"                    # rdevminor
        + f"{len(name_b):08X}".encode()  # namesize
        + b"00000000"                    # check
    )
    assert len(hdr) == 110
    out = hdr + name_b
    out += b"\0" * ((-len(out)) % 4)
    out += data
    out += b"\0" * ((-len(out)) % 4)
    return out


def build_cpio(files: list[tuple[str, bytes]]) -> bytes:
    out = bytearray()
    for i, (name, data) in enumerate(files, start=1):
        out += cpio_entry(name, data, i)
    out += cpio_entry("TRAILER!!!", b"", len(files) + 1)
    return bytes(out)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--kernel", required=True, help="raw ARM64 kernel-qeaf.bin")
    ap.add_argument("--bootargs", default="console=ttyMSM0,115200n8 earlycon=msm_geni_serial,0x880000 qeaf.kernel=1\n")
    ap.add_argument("--dtb", default=None, help="optional violet.dtb to include for reference")
    ap.add_argument("--initrd-out", default=None)
    ap.add_argument("--out", default=None, help="optional boot.img output (calls build_native_boot.sh)")
    a = ap.parse_args()

    kernel = open(a.kernel, "rb").read()
    if kernel[0x38:0x3c] != b"ARM\x64":
        raise SystemExit("kernel is not an ARM64 Image (missing ARM\\x64 at 0x38)")
    img_size = struct.unpack_from("<Q", kernel, 0x10)[0]
    if img_size < len(kernel):
        raise SystemExit("ARM64 image_size at 0x10 is smaller than file")

    files = [
        ("kernel.bin", kernel),
        ("bootargs.txt", a.bootargs.encode("utf-8")),
    ]
    if a.dtb:
        files.append(("violet.dtb", open(a.dtb, "rb").read()))
    digest = hashlib.sha256(kernel).hexdigest()
    manifest = f"{digest}  kernel.bin\n".encode("ascii")
    files.append(("MANIFEST.SHA256", manifest))

    cpio = build_cpio(files)
    # LZMA-alone (same format as the existing violet initramfs .cpio.lzma).
    lz = lzma.compress(cpio, format=lzma.FORMAT_ALONE,
                       filters=[{"id": lzma.FILTER_LZMA1, "preset": 6}])
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    initrd_out = a.initrd_out or os.path.join(root, "out", "qeaf-initramfs.cpio.lzma")
    os.makedirs(os.path.dirname(initrd_out), exist_ok=True)
    open(initrd_out, "wb").write(lz)
    print("kernel.bin: %d bytes sha256=%s" % (len(kernel), digest))
    print("initramfs: cpio=%d lzma=%d -> %s" % (len(cpio), len(lz), initrd_out))
    assert lzma.decompress(lz) == cpio, "lzma roundtrip failed"

    if a.out:
        env = dict(os.environ)
        env["NATIVE_KERNEL"] = os.path.join(root, "out", "qeaf-bootloader", "Image.gz")
        env["NATIVE_INITRAMFS"] = initrd_out
        env["NATIVE_BOOT_OUT"] = a.out
        subprocess.run(["bash", os.path.join(root, "build", "build_native_boot.sh")],
                       env=env, check=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
