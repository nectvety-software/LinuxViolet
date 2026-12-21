"""Host test for mtp-responder: drives the MTP core over FIFO streams.

Build and run (needs gcc, POSIX FIFOs - run in WSL/Linux):
  gcc -O1 -o mtp-responder-host mtp-responder.c
  python3 test_mtp.py
"""

import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent
BIN = Path(os.environ.get("MTP_BIN", str(ROOT / "mtp-responder-host")))
STORAGE = 0x00010001

GET_DEVICE_INFO = 0x1001
OPEN_SESSION = 0x1002
CLOSE_SESSION = 0x1003
GET_STORAGE_IDS = 0x1004
GET_STORAGE_INFO = 0x1005
GET_OBJECT_HANDLES = 0x1007
GET_OBJECT_INFO = 0x1008
GET_OBJECT = 0x1009
DELETE_OBJECT = 0x100B
SEND_OBJECT_INFO = 0x100C
SEND_OBJECT = 0x100D
GET_PARTIAL_OBJECT = 0x101B

CT_COMMAND, CT_DATA, CT_RESPONSE = 1, 2, 3


def mtp_str(s):
    u = s.encode("utf-16-le") + b"\0\0"
    return bytes([len(u) // 2]) + u


def object_info(name, size, parent=1, fmt=0x3000):
    b = struct.pack("<IHHIHIIIIII", STORAGE, fmt, 0, size, 0, 0, 0, 0, 0, 0, 0)
    b += struct.pack("<IHII", parent, 0, 0, 0)
    b += mtp_str(name) + mtp_str("20260101T000000") + mtp_str("20260101T000000")
    b += mtp_str("")
    return b


class Session:
    """One live mtp-responder process over FIFOs."""

    def __init__(self, root, td):
        inp, outp = Path(td) / "in", Path(td) / "out"
        os.mkfifo(inp)
        os.mkfifo(outp)
        self.proc = subprocess.Popen([str(BIN), "--pipe", str(inp), str(outp),
                                     "--root", str(root)])
        self.wf = open(inp, "wb", buffering=0)
        self.rf = open(outp, "rb", buffering=0)
        self.tid = 1

    @staticmethod
    def _container(t, code, tid, params=b"", data=b""):
        payload = params + data
        return struct.pack("<IHHI", 12 + len(payload), t, code, tid) + payload

    def send(self, op, *params, data=None):
        p = b"".join(struct.pack("<I", v) for v in params)
        blob = self._container(CT_COMMAND, op, self.tid, p)
        if data is not None:
            blob += self._container(CT_DATA, op, self.tid, b"", data)
        self.wf.write(blob)
        tid = self.tid
        self.tid += 1
        return tid

    def _read_exact(self, n):
        buf = b""
        while len(buf) < n:
            b = self.rf.read(n - len(buf))
            if not b:
                raise SystemExit("responder closed the stream")
            buf += b
        return buf

    def recv(self):
        length, t, code, tid = struct.unpack("<IHHI", self._read_exact(12))
        payload = self._read_exact(length - 12) if length > 12 else b""
        return (t, code, tid, payload)

    def xfer(self, op, *params, data=None, ncont=2):
        self.send(op, *params, data=data)
        return [self.recv() for _ in range(ncont)]

    def close(self):
        self.wf.close()
        self.rf.close()
        self.proc.wait(timeout=10)


def check(cond, msg):
    if not cond:
        raise SystemExit("FAIL " + msg)
    print("ok   " + msg)


def main():
    if not BIN.exists():
        raise SystemExit(f"missing {BIN} - compile first")
    with tempfile.TemporaryDirectory() as td:
        root = Path(td) / "store"
        root.mkdir()
        (root / "hello.txt").write_text("hello mtp\n")
        (root / "sub").mkdir()
        (root / "sub" / "inner.bin").write_bytes(b"\x01\x02\x03")
        (root / "big.bin").write_bytes(bytes(range(256)) * 4)

        s = Session(root, td)

        data, resp = s.xfer(GET_DEVICE_INFO)
        check(data[0] == CT_DATA and
              b"N\x00o\x00v\x00a\x00L\x00i\x00n\x00u\x00x\x00" in data[3],
              "GetDeviceInfo carries the model string")
        check(resp[1] == 0x2001, "GetDeviceInfo OK")

        check(s.xfer(OPEN_SESSION, 1, ncont=1)[0][1] == 0x2001, "OpenSession OK")
        check(s.xfer(OPEN_SESSION, 2, ncont=1)[0][1] == 0x201E,
              "second OpenSession rejected")

        data = s.xfer(GET_STORAGE_IDS)[0]
        check(struct.unpack("<II", data[3][:8]) == (1, STORAGE),
              "GetStorageIDs returns the storage")
        data, resp = s.xfer(GET_STORAGE_INFO, STORAGE)
        check(resp[1] == 0x2001 and len(data[3]) > 20, "GetStorageInfo OK")

        data, resp = s.xfer(GET_OBJECT_HANDLES, STORAGE, 0, 0)
        n = struct.unpack("<I", data[3][:4])[0]
        handles = list(struct.unpack(f"<{n}I", data[3][4:4 + 4 * n]))
        check(n == 3, f"root has 3 entries ({n})")
        check(struct.unpack("<I", resp[3][:4])[0] == n,
              "GetObjectHandles response lists the count")

        # map handle -> name through GetObjectInfo
        info = {}
        for h in handles:
            d, r = s.xfer(GET_OBJECT_INFO, h)
            name = d[3][52:]
            ln = name[0]
            info[h] = name[1:1 + 2 * ln].decode("utf-16-le").rstrip("\0")
        check(sorted(info.values()) == ["big.bin", "hello.txt", "sub"],
              f"GetObjectInfo names {sorted(info.values())}")

        htxt = [h for h, v in info.items() if v == "hello.txt"][0]
        d, r = s.xfer(GET_OBJECT, htxt)
        check(d[3] == b"hello mtp\n", "GetObject returns file content")

        hbig = [h for h, v in info.items() if v == "big.bin"][0]
        d, r = s.xfer(GET_OBJECT, hbig)
        check(d[3] == bytes(range(256)) * 4, "GetObject streams a 1 KiB file")
        d, r = s.xfer(GET_PARTIAL_OBJECT, hbig, 100, 16)
        check(d[3] == (bytes(range(256)) * 4)[100:116], "GetPartialObject range")

        hsub = [h for h, v in info.items() if v == "sub"][0]
        d, r = s.xfer(GET_OBJECT_HANDLES, STORAGE, 0, hsub)
        n = struct.unpack("<I", d[3][:4])[0]
        check(n == 1, "subfolder lists its child")

        # upload: SendObject is command -> response -> data container
        # (the response accepts the handle BEFORE the data phase;
        # answering after the data deadlocks against real drivers)
        payload = b"uploaded via mtp\n"
        r = s.xfer(SEND_OBJECT_INFO, STORAGE, 1, data=object_info("up.txt", len(payload)),
                   ncont=1)[0]
        up_handle = struct.unpack("<III", r[3])[2]
        check(r[1] == 0x2001, "SendObjectInfo OK")
        tid = s.send(SEND_OBJECT, up_handle)
        r = s.recv()
        check(r[1] == 0x2001, "SendObject response precedes data")
        s.wf.write(s._container(CT_DATA, SEND_OBJECT, tid, b"", payload))
        s.xfer(GET_STORAGE_IDS, ncont=2)  # flush: responder is sequential
        check((root / "up.txt").read_bytes() == payload, "uploaded file matches")

        # Windows WUDF sends SendObject with no handle parameter
        r = s.xfer(SEND_OBJECT_INFO, STORAGE, 1, data=object_info("up2.txt", len(payload)),
                   ncont=1)[0]
        check(r[1] == 0x2001, "second SendObjectInfo OK")
        tid = s.send(SEND_OBJECT)
        r = s.recv()
        check(r[1] == 0x2001, "SendObject without handle param accepted")
        s.wf.write(s._container(CT_DATA, SEND_OBJECT, tid, b"", payload))
        s.xfer(GET_STORAGE_IDS, ncont=2)  # flush: responder is sequential
        check((root / "up2.txt").read_bytes() == payload, "second upload matches")

        # Windows folder creation: SendObjectInfo with folder format,
        # no SendObject/data phase at all
        r = s.xfer(SEND_OBJECT_INFO, STORAGE, 1,
                   data=object_info("newdir", 0, fmt=0x3001), ncont=1)[0]
        check(r[1] == 0x2001, "folder SendObjectInfo OK")
        dir_handle = struct.unpack("<III", r[3])[2]
        check((root / "newdir").is_dir(), "folder created on disk")
        s.xfer(GET_STORAGE_IDS, ncont=2)  # flush: responder is sequential
        d, r = s.xfer(GET_OBJECT_HANDLES, STORAGE, 0, dir_handle)
        n = struct.unpack("<I", d[3][:4])[0]
        check(n == 0, "new folder lists empty")
        check(r[1] == 0x2001, "GetObjectHandles on new folder OK")

        # uploading into the newly created folder must work too
        r = s.xfer(SEND_OBJECT_INFO, STORAGE, dir_handle,
                   data=object_info("inner.txt", len(payload), parent=dir_handle),
                   ncont=1)[0]
        check(r[1] == 0x2001, "SendObjectInfo into new folder OK")
        tid = s.send(SEND_OBJECT)
        r = s.recv()
        check(r[1] == 0x2001, "SendObject into new folder accepted")
        s.wf.write(s._container(CT_DATA, SEND_OBJECT, tid, b"", payload))
        s.xfer(GET_STORAGE_IDS, ncont=2)  # flush
        check((root / "newdir" / "inner.txt").read_bytes() == payload,
              "file inside new folder matches")

        # Some drivers still send SendObject for the just-created folder
        r = s.xfer(SEND_OBJECT_INFO, STORAGE, 1,
                   data=object_info("newdir2", 0, fmt=0x3001), ncont=1)[0]
        check(r[1] == 0x2001, "second folder SendObjectInfo OK")
        dir2_handle = struct.unpack("<III", r[3])[2]
        check(s.xfer(SEND_OBJECT, dir2_handle, ncont=1)[0][1] == 0x2001,
              "SendObject for folder accepted")
        check((root / "newdir2").is_dir(), "second folder on disk")

        # PC-supplied names must stay inside the shared tree
        r = s.xfer(SEND_OBJECT_INFO, STORAGE, 1,
                   data=object_info("../evil.txt", 4), ncont=1)[0]
        check(r[1] == 0x201D, "SendObjectInfo rejects path traversal")

        # delete
        check(s.xfer(DELETE_OBJECT, up_handle, ncont=1)[0][1] == 0x2001,
              "DeleteObject OK")
        check(not (root / "up.txt").exists(), "deleted file is gone")

        check(s.xfer(CLOSE_SESSION, ncont=1)[0][1] == 0x2001, "CloseSession OK")
        s.close()

    print("PASS mtp-responder")
    return 0


if __name__ == "__main__":
    sys.exit(main())
