#!/usr/bin/env python3
"""Build an Android boot image (header v2) using the OTA boot.img header as template."""
import argparse
import struct


def pad_to(data, page):
    return data + b"\0" * ((-len(data)) % page)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--template", required=True)
    ap.add_argument("--kernel", required=True)
    ap.add_argument("--ramdisk", required=True)
    ap.add_argument("--dtb", required=True)
    ap.add_argument("--cmdline", default=None)
    ap.add_argument("--out", required=True)
    ap.add_argument("--kernel-addr", type=lambda s: int(s, 0), default=None)
    ap.add_argument("--ramdisk-addr", type=lambda s: int(s, 0), default=None)
    ap.add_argument("--dtb-addr", type=lambda s: int(s, 0), default=None)
    a = ap.parse_args()

    tmpl = open(a.template, "rb").read()
    hdr = bytearray(tmpl[:4096])
    assert hdr[:8] == b"ANDROID!", "template is not an Android boot image"
    page, = struct.unpack_from("<I", hdr, 36)
    hver, = struct.unpack_from("<I", hdr, 40)
    assert hver == 2, f"template header_version={hver}, expected 2"

    kernel = open(a.kernel, "rb").read()
    ramdisk = open(a.ramdisk, "rb").read()
    dtb = open(a.dtb, "rb").read()

    struct.pack_into("<I", hdr, 8, len(kernel))
    struct.pack_into("<I", hdr, 16, len(ramdisk))
    struct.pack_into("<I", hdr, 1648, len(dtb))
    if a.kernel_addr is not None:
        struct.pack_into("<I", hdr, 12, a.kernel_addr)
    if a.ramdisk_addr is not None:
        struct.pack_into("<I", hdr, 20, a.ramdisk_addr)
    if a.dtb_addr is not None:
        struct.pack_into("<I", hdr, 1652, a.dtb_addr)
    if a.cmdline is not None:
        cb = a.cmdline.encode() + b"\0"
        assert len(cb) <= 512
        hdr[64:64 + 512] = cb + b"\0" * (512 - len(cb))

    out = bytearray(pad_to(bytes(hdr), page))
    out += pad_to(kernel, page)
    out += pad_to(ramdisk, page)
    out += pad_to(dtb, page)
    open(a.out, "wb").write(out)

    print(f"page={page} header_v2 kernel={len(kernel)} ramdisk={len(ramdisk)} dtb={len(dtb)}")
    print(f"total={len(out)} ({len(out) / 1024 / 1024:.1f} MiB) -> {a.out}")


if __name__ == "__main__":
    main()
