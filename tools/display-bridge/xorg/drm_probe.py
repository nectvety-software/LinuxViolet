#!/usr/bin/env python3
# Phase 0 probe: liệt kê connector + property của /dev/dri/card0 (DRM ioctl qua ctypes)
import ctypes, fcntl, os, struct

libc = ctypes.CDLL("libc.so.6", use_errno=True)
fd = os.open("/dev/dri/card0", os.O_RDWR | os.O_CLOEXEC)
print("fd", fd)

class Res(ctypes.Structure):
    _fields_ = [
        ("fb_id_ptr", ctypes.c_uint64), ("crtc_id_ptr", ctypes.c_uint64),
        ("connector_id_ptr", ctypes.c_uint64), ("encoder_id_ptr", ctypes.c_uint64),
        ("count_fbs", ctypes.c_uint32), ("count_crtcs", ctypes.c_uint32),
        ("count_connectors", ctypes.c_uint32), ("count_encoders", ctypes.c_uint32),
        ("min_width", ctypes.c_uint32), ("max_width", ctypes.c_uint32),
        ("min_height", ctypes.c_uint32), ("max_height", ctypes.c_uint32),
    ]

r = Res()
buf = bytearray(4 * 128 * 8)
base = ctypes.addressof(ctypes.c_char.from_buffer(buf))
r.connector_id_ptr = base
r.crtc_id_ptr = base + 1024
r.encoder_id_ptr = base + 2048
r.fb_id_ptr = base + 3072
r.count_connectors = 32
rc = libc.ioctl(fd, 0xc04064a0, ctypes.byref(r))
print("GETRESOURCES rc", rc, "errno", ctypes.get_errno(),
      "connectors", r.count_connectors, "crtcs", r.count_crtcs)
conn_ids = struct.unpack_from("<%dI" % r.count_connectors, buf, 0)

class Conn(ctypes.Structure):
    _fields_ = [
        ("encoders_ptr", ctypes.c_uint64), ("modes_ptr", ctypes.c_uint64),
        ("props_ptr", ctypes.c_uint64), ("prop_values_ptr", ctypes.c_uint64),
        ("count_modes", ctypes.c_uint32), ("count_props", ctypes.c_uint32),
        ("count_encoders", ctypes.c_uint32), ("encoder_id", ctypes.c_uint32),
        ("connector_id", ctypes.c_uint32), ("connector_type", ctypes.c_uint32),
        ("connector_type_id", ctypes.c_uint32), ("connection", ctypes.c_uint32),
        ("mm_width", ctypes.c_uint32), ("mm_height", ctypes.c_uint32),
        ("subpixel", ctypes.c_uint32), ("pad", ctypes.c_uint32),
    ]

class Prop(ctypes.Structure):
    _fields_ = [
        ("values_ptr", ctypes.c_uint64), ("enum_blob_ptr", ctypes.c_uint64),
        ("prop_id", ctypes.c_uint32), ("flags", ctypes.c_uint32),
        ("name", ctypes.c_char * 32),
        ("count_values", ctypes.c_uint32), ("count_enum_blobs", ctypes.c_uint32),
    ]

for cid in conn_ids:
    cbuf = bytearray(16384)
    cbase = ctypes.addressof(ctypes.c_char.from_buffer(cbuf))
    c = Conn()
    c.encoders_ptr = cbase
    c.modes_ptr = cbase + 1024
    c.props_ptr = cbase + 4096
    c.prop_values_ptr = cbase + 8192
    c.count_modes = 0
    c.count_props = 64
    c.count_encoders = 8
    c.connector_id = cid
    rc = libc.ioctl(fd, 0xc05064a7, ctypes.byref(c))
    if rc != 0:
        print("connector", cid, "GETCONNECTOR err", ctypes.get_errno())
        continue
    props = struct.unpack_from("<%dI" % c.count_props, cbuf, 4096)
    vals = struct.unpack_from("<%dQ" % c.count_props, cbuf, 8192)
    print("connector id=%d type=%d/%d connection=%d props=%d modes=%d" %
          (cid, c.connector_type, c.connector_type_id, c.connection,
           c.count_props, c.count_modes))
    for pid, val in zip(props, vals):
        pb = bytearray(2048)
        pbase = ctypes.addressof(ctypes.c_char.from_buffer(pb))
        p = Prop()
        p.values_ptr = pbase
        p.enum_blob_ptr = pbase + 1024
        p.prop_id = pid
        p.count_values = 32
        p.count_enum_blobs = 32
        rc = libc.ioctl(fd, 0xc04064aa, ctypes.byref(p))
        if rc != 0:
            print("   prop", pid, "GETPROPERTY err", ctypes.get_errno())
            continue
        name = p.name.decode("utf-8", "replace").split("\0")[0]
        kinds = []
        f = p.flags
        if f & 1: kinds.append("BITMASK")
        if f & 2: kinds.append("RANGE")
        if f & 4: kinds.append("ENUM")
        if f & 8: kinds.append("BLOB")
        if f & 0x10: kinds.append("OBJECT")
        if f & 0x20: kinds.append("SIGNED")
        if f & 0x40: kinds.append("ATOMIC")
        print("   prop %-22s id=%-4d flags=0x%02x %-28s values=%d enums=%d val=%d" %
              (name, pid, f, ",".join(kinds) or "NONE", p.count_values,
               p.count_enum_blobs, val))
os.close(fd)
