"""Autonomous QEAF USB debug-over-SSH loop (no Linux/Android on QEAF itself).

How it works:
  1. Phone is temporarily booted into the known-good NovaLinux recovery (p77),
     which provides USB RNDIS (192.168.42.1) + Dropbear SSH. Recovery is used ONLY
     as a flashing + log-readback console; the OS under test is pure-Rust QEAF
     inside boot (p76).
  2. PC uploads freestanding `blkio` (ET_DYN, runs via /lib/ld-musl-aarch64.so.1)
     and writes the QEAF boot image directly to /dev/mmcblk0p76 (byte-for-byte
     readback-verified inside blkio).
  3. PC ensures BCB in misc (p50) is clean (2048 zeros, like `nova-bcb clear`),
     then issues a normal reboot -> ABL boots QEAF from p76.
  4. QEAF observes USB for 10 s, writes a `QEAFLOGD` trace dump to p76 + 32 MiB
     (well past the ~27.4 MiB boot image), writes BCB `boot-recovery` + IMEM
     restart_reason 0x77665502 and resets via PSCI -> boots back into recovery.
  5. PC waits for SSH over USB RNDIS, clears BCB on misc back to zeros, reads the
     dump from /dev/mmcblk0p76 offset 32 MiB via `pread`, and decodes it into a
     human-readable report in out/usb-logs/.

Usage (Windows Python with paramiko, e.g. D:\\Program\\Python\\python.exe):
  python tools/qeaf_usb_loop.py probe
  python tools/qeaf_usb_loop.py auto out/boot-qeaf.img
  python tools/qeaf_usb_loop.py fetch [--clear-bcb]
"""

import argparse
import hashlib
import os
import struct
import subprocess
import sys
import time
import zlib
from pathlib import Path

import paramiko

ROOT = Path(__file__).resolve().parent.parent
BLKIO_SO = ROOT / "out" / "diag-tool" / "blkio_static"
PTOOL = ROOT / "out" / "phone-tool" / "ptool"

HOST = os.environ.get("PHONE_HOST", "192.168.42.1")
USER = os.environ.get("PHONE_USER", "root")
PASS = os.environ.get("PHONE_PASS", "novalinux")

LOADER = "/lib/ld-musl-aarch64.so.1"
R_BLKIO = "/tmp/qeaf_blkio"
R_PTOOL = "/tmp/qeaf_ptool"
BOOT_DEV = "/dev/mmcblk0p76"
MISC_DEV = "/dev/mmcblk0p50"

# Keep in sync with kernel-qeaf/src/usb_log_dump.rs
DUMP_SIZE = 0x19000  # 102400 bytes = 200 sectors
META_OFF = 0x100
META_WORDS = 64
TRACE_OFF = 0x1000
RING_OFF = 0x9000
RING_MAX = 64 * 1024
DUMP_BOOT_BYTE_OFF = 32 * 1024 * 1024

# Tags from kernel-qeaf/src/usb_trace.rs
T_STAGE, T_EV, T_SETUP, T_CMD, T_EPCFG, T_STATE, T_TRB, T_TRBDONE, T_POLL = range(1, 10)


def connect(timeout=8.0):
    c = paramiko.SSHClient()
    c.set_missing_host_key_policy(paramiko.AutoAddPolicy())
    c.connect(HOST, username=USER, password=PASS, timeout=timeout,
              banner_timeout=timeout, auth_timeout=timeout)
    return c


def exec_run(client, command, data=None, timeout=180):
    chan = client.get_transport().open_session()
    chan.settimeout(timeout)
    chan.set_combine_stderr(False)
    chan.exec_command(command)
    if data is not None:
        chan.sendall(data)
    chan.shutdown_write()
    out = bytearray()
    err = bytearray()
    deadline = time.time() + timeout
    while True:
        if chan.recv_ready():
            out.extend(chan.recv(65536))
        if chan.recv_stderr_ready():
            err.extend(chan.recv_stderr(65536))
        if chan.exit_status_ready() and not chan.recv_ready() and not chan.recv_stderr_ready():
            break
        if time.time() > deadline:
            chan.close()
            raise TimeoutError("SSH command timed out: " + command[:120])
        time.sleep(0.01)
    while chan.recv_ready():
        out.extend(chan.recv(65536))
    while chan.recv_stderr_ready():
        err.extend(chan.recv_stderr(65536))
    rc = chan.recv_exit_status()
    chan.close()
    return rc, bytes(out), bytes(err)


def put_octal(client, data, remote):
    """Write bytes using only POSIX shell builtins (recovery has no cat/sftp)."""
    quoted = "'" + remote.replace("'", "'\\''") + "'"
    chan = client.get_transport().open_session()
    chan.settimeout(180)
    chan.exec_command("while IFS= read -r line; do printf '%b' \"$line\"; done > " + quoted)
    for off in range(0, len(data), 1024):
        chunk = data[off:off + 1024]
        line = "".join("\\%03o" % b for b in chunk).encode("ascii") + b"\n"
        chan.sendall(line)
    chan.shutdown_write()
    rc = chan.recv_exit_status()
    chan.close()
    if rc != 0:
        raise RuntimeError("remote write failed rc=%d" % rc)


def blkio_cmd(*args):
    return "%s %s" % (R_BLKIO, " ".join(str(a) for a in args))


def ensure_helper(client):
    put_octal(client, PTOOL.read_bytes(), R_PTOOL)
    data = BLKIO_SO.read_bytes()
    put_octal(client, data, R_BLKIO)
    rc, out, err = exec_run(client, "%s %s chmod 755 %s" % (LOADER, R_PTOOL, R_BLKIO))
    if rc != 0:
        raise RuntimeError("blkio chmod failed rc=%d err=%s" % (rc, err[:120]))
    rc, out, err = exec_run(client, blkio_cmd("r", MISC_DEV, 0, 32))
    if rc != 0 or len(out) != 32:
        raise RuntimeError("blkio self-test failed rc=%d out=%d err=%s" % (rc, len(out), err[:120]))


def read_block(client, dev, off, length):
    rc, out, err = exec_run(client, blkio_cmd("r", dev, off, length), timeout=120)
    if rc != 0 or len(out) != length:
        raise RuntimeError("blkio read failed rc=%d len=%d/%d err=%s" % (rc, len(out), length, err[:160]))
    return out


def write_block(client, dev, off, data):
    rc, out, err = exec_run(client, blkio_cmd("w", dev, off, len(data)), data=data, timeout=300)
    if rc != 0:
        raise RuntimeError("blkio write failed rc=%d err=%s" % (rc, err[:200]))


def assert_block_devices(client):
    rc, _, _ = exec_run(client, "[ -b %s ] && [ -b %s ]" % (BOOT_DEV, MISC_DEV))
    if rc != 0:
        raise RuntimeError("expected eMMC block nodes %s / %s not found" % (BOOT_DEV, MISC_DEV))


def clear_bcb(client):
    zeros = b"\x00" * 2048
    write_block(client, MISC_DEV, 0, zeros)
    back = read_block(client, MISC_DEV, 0, 2048)
    if any(back):
        raise RuntimeError("misc BCB clear verify failed (nonzero bytes remain)")
    print("[misc] BCB cleared & verified (2048 zero bytes at p50 offset 0)")


def flash_image(client, image_path):
    img = Path(image_path).read_bytes()
    # Never overlap the 32 MiB log-dump area inside p76.
    if len(img) > DUMP_BOOT_BYTE_OFF:
        raise SystemExit("refuse: image (%d bytes) exceeds 32 MiB dump boundary" % len(img))
    if len(img) > 64 * 1024 * 1024:
        raise SystemExit("refuse: image larger than 64 MiB boot partition")
    assert_block_devices(client)
    t0 = time.time()
    print("[flash] writing %s (%d bytes, sha256=%s) -> %s offset 0" % (
        image_path, len(img), hashlib.sha256(img).hexdigest(), BOOT_DEV))
    write_block(client, BOOT_DEV, 0, img)
    # Independent PC-side full-range readback SHA-256 comparison.
    h = hashlib.sha256()
    off = 0
    while off < len(img):
        n = min(1024 * 1024, len(img) - off)
        h.update(read_block(client, BOOT_DEV, off, n))
        off += n
    if h.digest() != hashlib.sha256(img).digest():
        raise RuntimeError("full-image PC SHA-256 readback mismatch after flash!")
    print("[flash] VERIFIED full-image SHA-256 readback in %.1fs (sha256=%s)" % (time.time() - t0, h.hexdigest()))


def reboot_normal(client):
    try:
        exec_run(client, blkio_cmd("reboot"), timeout=5)
    except Exception:
        pass  # phone resets immediately, dropping SSH


def wait_ssh(timeout_sec=120):
    t0 = time.time()
    last = ""
    while time.time() - t0 < timeout_sec:
        try:
            c = connect(timeout=5)
            rc, _, _ = exec_run(c, "true", timeout=5)
            if rc == 0:
                print("[ssh] connected in %.1fs" % (time.time() - t0))
                return c
            c.close()
        except Exception as exc:
            last = type(exc).__name__
        time.sleep(2)
    raise TimeoutError("SSH not reachable after %.0fs (last error: %s)" % (timeout_sec, last))


# ----------------------------- Decoder -----------------------------

STAT_NAMES = [
    "resets", "setups", "set_address", "set_config", "bulk_out", "bulk_in",
    "status_done", "connect_done", "dep_cmd_errs", "last_ev", "last_setup0", "last_setup1",
]
REG_NAMES = [
    "GCTL", "GUSB2PHYCFG", "GEVNTADRLO", "GEVNTSIZ", "GEVNTCOUNT", "DCFG", "DCTL", "DEVTEN",
    "DSTS", "DALEPENA", "DEPCMD0", "DEPCMDPAR1_0", "DEPCMD1", "HS_PHY_CTRL", "GSBUSCFG0", "GSBUSCFG1",
]
EP0_STATE = {0: "Setup", 1: "Data", 2: "Status"}
TRBCTL_NAMES = {1: "NORMAL", 2: "SETUP", 3: "STATUS2", 4: "STATUS3", 5: "DATA", 8: "LINK"}
CMD_NAMES = {
    1: "SETEPCONFIG", 2: "SETTRANSFRESOURCE", 4: "SETSTALL", 5: "CLEARSTALL",
    6: "STARTTRANSFER", 7: "UPDATETRANSFER_NR", 8: "ENDTRANSFER", 9: "DEPSTARTCFG",
}
REQ_NAMES = {
    0: "GET_STATUS", 1: "CLEAR_FEATURE", 3: "SET_FEATURE", 5: "SET_ADDRESS",
    6: "GET_DESCRIPTOR", 7: "SET_DESCRIPTOR", 8: "GET_CONFIGURATION", 9: "SET_CONFIGURATION",
    10: "GET_INTERFACE", 11: "SET_INTERFACE",
}
DT_NAMES = {1: "DEVICE", 2: "CONFIG", 3: "STRING", 6: "DEVICE_QUALIFIER", 15: "BOS"}
SETUP_ACT = {
    1: "dev_desc", 2: "cfg_desc", 3: "str_desc", 4: "set_addr", 5: "set_cfg",
    6: "other_ok", 7: "STALL", 8: "qualifier",
}


def decode_setup(su0, su1, act):
    bm, req, val, idx, length = struct.unpack("<BBHHH", struct.pack("<II", su0, su1))
    extra = ""
    if req == 6:
        extra = "(%s)" % DT_NAMES.get(val >> 8, hex(val >> 8)) + ((" idx=%d" % (val & 0xff)) if (val >> 8) == 3 else "")
    elif req in (5, 9):
        extra = "(%d)" % val
    rname = REQ_NAMES.get(req, "REQ_%d" % req)
    return "bm=0x%02x %-16s%s len=%d [%s]" % (bm, rname, extra, length, SETUP_ACT.get(act, str(act)))


EP1_OUT_NUM = 2
EP1_IN_NUM = 3


def decode_trace(records):
    lines = []
    poll_count = 0
    last_poll = None
    poll_first = None
    for tag, a, b, c in records:
        if tag == T_POLL:
            poll_count += 1
            if poll_first is None:
                poll_first = (a, b, c)
            last_poll = (a, b, c)
            continue
        if tag == T_STAGE:
            if a == 0x100:
                lines.append("RESET          ep0state=%s busy_flags=0x%x" % (EP0_STATE.get(b, str(b)), c))
            elif (a & 0xffff0000) == 0xb000:
                lines.append("SKIP_ARM(ep%d) ep0state=%s (already busy)" % (a & 0xff, EP0_STATE.get(b, str(b))))
            elif a == 0xd000:
                lines.append("DCFG_SET_ADDR  DCFG=0x%08x addr=%d (0x%x)" % (b, c, b))
            elif a == 0xb110:
                lines.append("BULK_PRESTART  OUT(res=%d busy=%d) IN(res=%d busy=%d)" % (b & 0xff, (b >> 8) & 1, c & 0xff, (c >> 8) & 1))
            elif a == 0xb0a0:
                lines.append("BULK_OUT_RING  queued=%d res=%d" % (b, c))
            elif a == 0xb119:
                lines.append("TX_BATCH_STAGE count=%d ep1_in_busy=%d" % (b, c))
            elif a == 0xb121:
                lines.append("TX_RING_ENQ    trb_slot=%d len=%d" % (b, c))
            elif a == 0xb122:
                lines.append("TX_TRB_REAP    next_deq=%d still_queued=%d" % (b, c))
            elif a == 0xb123:
                lines.append("IN_START_FAIL  retry=%d queued=%d" % (b, c))
            elif a == 0xb124:
                lines.append("IN_UPD_FAIL    res=%d queued=%d" % (b, c))
            else:
                lines.append("STAGE          a=0x%x b=0x%x c=0x%x" % (a, b, c))
        elif tag == T_EV:
            if a & 1:
                dev_ev = (a >> 8) & 0x0f
                ename = {0: "DISCONNECT", 1: "USB_RESET", 2: "CONNECT_DONE", 3: "LINKSTS_CHANGE",
                         4: "SUSPEND", 5: "Hibernation", 6: "LinkStatus"}.get(dev_ev, "DEV_%d" % dev_ev)
                lines.append("EV DEV %-18s raw=0x%08x slot=%d" % (ename, a, b))
            else:
                ep = (a >> 1) & 0x1f
                etype = (a >> 6) & 0xf
                status = (a >> 12) & 0xf
                ename = {1: "XferComplete", 2: "XferInProgress", 3: "XferNotReady", 4: "RxTxFifoEvt", 6: "StreamEvt", 7: "EPCmdCmpl", 0xa: "Error"}.get(etype, "ET%d" % etype)
                st_s = ""
                if etype == 3:
                    st_s = {1: "(CTRL_DATA)", 2: "(CTRL_STATUS)"}.get(status, "(st=%d)" % status)
                lines.append("EV EP ep=%-2d %-13s %s raw=0x%08x state=%s" % (ep, ename, st_s, a, EP0_STATE.get(c, c)))
        elif tag == T_SETUP:
            lines.append("SETUP          " + decode_setup(a, b, c))
        elif tag == T_CMD:
            cmd = b & 0xff
            status = (c >> 12) & 0xf
            ri = (c >> 16) & 0x7f
            cmdact = 1 if (c & (1 << 10)) else 0
            lines.append("DEPCMD ep=%-2d %-18s status=0x%x ri=%-3d cmdact=%d raw=0x%08x" % (
                a, CMD_NAMES.get(cmd, hex(cmd)), status, ri, cmdact, c))
        elif tag == T_EPCFG:
            lines.append("EPCFG  ep=%-2d p0=0x%08x p1=0x%08x" % (a, b, c))
        elif tag == T_STATE:
            lines.append("STATE  %s -> %s (extra=0x%x)" % (EP0_STATE.get(a, a), EP0_STATE.get(b, b), c))
        elif tag == T_TRB:
            tctl = (c >> 4) & 0xf
            flags = []
            if c & 1: flags.append("HWO")
            if c & 2: flags.append("LST")
            if c & 4: flags.append("CHN")
            if c & (1 << 10): flags.append("ISP_IMI")
            if c & (1 << 11): flags.append("IOC")
            lines.append("TRB_ARM ep=%d type=%s len=%d ctrl=0x%08x (%s)" % (a, TRBCTL_NAMES.get(tctl, tctl), b & 0xffffff, c, "|".join(flags)))
        elif tag == T_TRBDONE:
            tsts = (b >> 28) & 0xf
            rem = b & 0xffffff
            if a in (EP1_OUT_NUM, EP1_IN_NUM):
                lines.append("TRB_DONE ep=%d trbsts=%d rem=%d raw_size=0x%08x ctrl=0x%08x" % (a, tsts, rem, b, c))
            else:
                lines.append("TRB_DONE ep=%d trbsts=%d (4=SETUP_PENDING) rem=%d raw_size=0x%08x state=%s" % (
                    a, tsts, rem, b, EP0_STATE.get(c, c)))
        else:
            lines.append("UNKNOWN tag=%d a=0x%x b=0x%x c=0x%x" % (tag, a, b, c))

    summary = []
    if last_poll is not None:
        summary.append("periodic poll snapshots: %d (DSTS=0x%08x EVCNT=%d DCTL=0x%08x first=%s last=%s)" % (
            poll_count, last_poll[0], last_poll[1], last_poll[2], poll_first, last_poll))
    return summary, lines


def decode_ringlog(raw):
    out = []
    if len(raw) < 64 or raw[:8] != b"QEAFLOG1":
        return ["(RingLog magic missing: %r)" % raw[:16]]
    head = struct.unpack_from("<I", raw, 8)[0]
    pos = 64
    limit = min(len(raw), 64 + head) if head else min(len(raw), 4096)
    while pos + 4 <= limit:
        ln = struct.unpack_from("<H", raw[pos:pos + 2])[0]
        if ln == 0 or ln > 1024 or pos + 2 + ln + 2 > limit:
            break
        payload = raw[pos + 2:pos + 2 + ln]
        out.append(payload.decode("ascii", "replace"))
        pos += 2 + ln + 2
    return out


def decode_dump(data):
    lines_out = []
    if len(data) < DUMP_SIZE:
        return "SHORT DUMP: got %d bytes, expected %d\n" % (len(data), DUMP_SIZE)
    magic = data[:8]
    version = struct.unpack_from("<I", data, 8)[0]
    crc_hdr = struct.unpack_from("<I", data, 12)[0]
    meta = list(struct.unpack_from("<%dI" % META_WORDS, data, META_OFF))
    crc_calc = zlib.crc32(data[META_OFF:META_OFF + META_WORDS * 4]) & 0xffffffff

    lines_out.append("magic=%r version=%d crc_ok=%s (hdr=0x%08x calc=0x%08x)" % (
        magic, version, crc_hdr == crc_calc, crc_hdr, crc_calc))
    lines_out.append("elapsed_ms=%d usb_flags=0x%x gsnpsid=0x%08x ghwparams0=0x%08x probe_dsts=0x%08x" % (
        meta[1], meta[2], meta[3], meta[4], meta[5]))
    if data[0x40:0x44] == b"LIVE":
        bc_code, bc_seq, bc_a, bc_b, bc_cnt = struct.unpack_from("<IIIII", data, 0x44)
        BC_NAMES = {
            0xd001: "DEPCMD write about to start (par0..2 next)",
            0xd002: "DEPCMD CMDACT written, polling DEPCMD next",
            0xd003: "DEPCMD polling done",
            0xb201: "UPDATETRANSFER about to write DEPCMD",
            0xb202: "UPDATETRANSFER DEPCMD written, reading back next",
            0xb203: "UPDATETRANSFER DEPCMD read back done",
            0xb301: "write_trb before TRB dcache clean",
            0xb302: "write_trb after TRB dcache clean",
            0xb401: "poll entry after GEVNTCOUNT read",
            0xb402: "poll before GEVNTCOUNT ack write",
            0xb403: "poll after GEVNTCOUNT ack write",
            0xb701: "service_bulk_out before handle_packet",
            0xb702: "service_bulk_out after handle_packet",
        }
        lines_out.append(
            "LAST LIVE MMIO BREADCRUMB: code=0x%x (%s) a=0x%x b=0x%x seq=%d cnt_lo=0x%08x"
            % (bc_code, BC_NAMES.get(bc_code, "?"), bc_a, bc_b, bc_seq, bc_cnt))
    lines_out.append("emmc_attach_rc=%d (0=OK, else 1+block_err) gpt_ok=%d gadget_init_ok=%d poll_iters=%d" % (
        meta[6], meta[7], meta[44], meta[45]))
    lines_out.append("boot_lba=%d misc_lba=%d body_write_rc=%d (0=OK, else 1+block_err)" % (
        meta[8] | (meta[9] << 32), meta[10] | (meta[11] << 32), meta[43]))
    p_status, p_err = meta[46], meta[47]
    if meta[50] == 0x57445453:  # "WDTS": pre-arm recovery + watchdog armed at window start
        lines_out.append("Pre-arm PMIC recovery + APSS watchdog: status=0x%08x (0x70000001=OK) info/spare_ctl=0x%08x WDT_STS=0x%08x" % (
            p_status, p_err, meta[48]))
    else:
        lines_out.append("PMIC warm-reset config: status=0x%08x (bit31=attempt, bit30=ok, apid=0x%x) err=0x%08x tag=0x%08x" % (
            p_status, p_status & 0xffff, p_err, meta[50]))
        lines_out.append("  SOFT_RB_SPARE orig=0x%02x post=0x%02x | RST_CTL orig=0x%02x post=0x%02x" % (
            meta[48] & 0xff, (meta[48] >> 8) & 0xff, (meta[48] >> 16) & 0xff, (meta[48] >> 24) & 0xff))
        lines_out.append("  RST_CTL2 orig=0x%02x post=0x%02x | subtype=0x%02x rev2=0x%02x" % (
            meta[49] & 0xff, (meta[49] >> 8) & 0xff, (meta[49] >> 16) & 0xff, (meta[49] >> 24) & 0xff))
    lines_out.append("")
    lines_out.append("GadgetStats:")
    for i, name in enumerate(STAT_NAMES):
        val = meta[12 + i]
        lines_out.append("  %-15s = %d%s" % (name, val, (" (0x%x)" % val) if i >= 9 else ""))
    lines_out.append("")
    lines_out.append("DWC3 registers at dump time:")
    for i, name in enumerate(REG_NAMES):
        lines_out.append("  %-15s = 0x%08x" % (name, meta[24 + i]))

    trace_bytes = meta[40]
    nrec = trace_bytes // 16
    trace_slice = data[TRACE_OFF:TRACE_OFF + min(len(data) - TRACE_OFF, trace_bytes)]
    records = list(struct.iter_unpack("<4I", trace_slice))
    oldest = meta[51]
    if oldest > 0 and oldest < len(records):
        records = records[oldest:] + records[:oldest]
    poll_summary, ev_lines = decode_trace(records)

    lines_out.append("")
    lines_out.append("Trace: retained_records=%d total_pushed=%d trace_bytes=%d" % (nrec, meta[41], trace_bytes))
    lines_out.extend(poll_summary)
    lines_out.append("")
    lines_out.append("Event timeline (%d non-poll records):" % len(ev_lines))
    lines_out.extend(ev_lines)
    lines_out.append("")
    lines_out.append("RingLog strings:")
    lines_out.extend(decode_ringlog(data[RING_OFF:RING_OFF + RING_MAX]))
    return "\n".join(lines_out) + "\n"


def fetch_and_decode(client, out_prefix=None):
    data = read_block(client, BOOT_DEV, DUMP_BOOT_BYTE_OFF, DUMP_SIZE)
    return save_and_report(data, out_prefix, "qeaf-dump-")


def save_and_report(data, out_prefix=None, stem="qeaf-dump-"):
    out_dir = ROOT / "out" / "usb-logs"
    out_dir.mkdir(parents=True, exist_ok=True)
    ts = time.strftime("%Y%m%d-%H%M%S")
    prefix = out_dir / (stem + ts) if out_prefix is None else Path(out_prefix)
    Path(str(prefix) + ".bin").write_bytes(data)
    report = decode_dump(data)
    Path(str(prefix) + ".txt").write_text(report, encoding="utf-8")
    print(report[:12000])
    print("[report] saved %s and %s" % (str(prefix) + ".bin", str(prefix) + ".txt"))
    return report


PSTORE_DIR = "/tmp/qeaf_pstore"
# Standalone out/fastboot.exe fails with 0xC0000135 (STATUS_DLL_NOT_FOUND: missing
# sibling AdbWinApi.dll). Prefer the Android SDK platform-tools copy and verify
# --version actually succeeds before using any candidate.
FASTBOOT_CANDIDATES = [
    os.environ.get("QEAF_FASTBOOT", ""),
    r"C:\Users\doxuanhop\AppData\Local\Android\Sdk\platform-tools\fastboot.exe",
    str(ROOT / "out" / "ptools" / "fastboot.exe"),
    str(ROOT / "out" / "fastboot.exe"),
]
_RESOLVED_FB = None


def resolve_fastboot_exe(log_lines=None):
    global _RESOLVED_FB
    if _RESOLVED_FB is not None:
        return _RESOLVED_FB
    tried = []
    for cand in FASTBOOT_CANDIDATES:
        if not cand:
            continue
        p = Path(cand)
        if not p.exists():
            continue
        try:
            r = subprocess.run([str(p), "--version"], cwd=str(p.parent), capture_output=True, timeout=10)
            out = (r.stdout + r.stderr).decode("utf-8", "replace").strip()
            tried.append("%s rc=%d %r" % (p, r.returncode, out[:80]))
            if r.returncode == 0 and "fastboot" in out.lower():
                _RESOLVED_FB = p
                msg = "[fb-probe] using fastboot=%s (%s)" % (p, out.splitlines()[0] if out else "")
                print(msg)
                if log_lines is not None:
                    log_lines.append(msg)
                return p
        except Exception as e:
            tried.append("%s err=%s" % (p, e))
    raise RuntimeError("no working fastboot.exe found; tried: " + "; ".join(tried))


def _run_fastboot(fb, args, timeout=6):
    """Run fastboot.exe from its own directory; returns (rc, text) (rc=-1 on timeout/error)."""
    try:
        p = subprocess.run([str(fb)] + list(args), cwd=str(Path(fb).parent), capture_output=True, timeout=timeout)
        text = (p.stdout + p.stderr).decode("utf-8", "replace").strip()
        return p.returncode, text
    except subprocess.TimeoutExpired as e:
        raw = (e.stdout or b"") + (e.stderr or b"")
        return -1, "(timeout after %ss) %s" % (timeout, raw.decode("utf-8", "replace").strip())
    except Exception as e:
        return -1, "(error: %s)" % e


def _run_host(cmd, timeout=5):
    try:
        p = subprocess.run(cmd, capture_output=True, timeout=timeout)
        return (p.stdout + p.stderr).decode("utf-8", "replace").strip()
    except subprocess.TimeoutExpired:
        return "(timeout after %ss)" % timeout
    except Exception as e:
        return "(error: %s)" % e


def probe_fastboot_window(log_lines, total_wait_s=24.0):
    """Probe Windows fastboot enumeration while QEAF is inside its USB window."""
    fb = resolve_fastboot_exe(log_lines)
    t0 = time.time()
    # QEAF's 20 s window starts ~9 s after recovery reboot syscall; sleep 9 s so
    # we probe QEAF's own descriptor (not transient ABL fastboot) for ~15 s.
    time.sleep(9.0)
    attempt = 0
    found_dev = False
    while time.time() - t0 < total_wait_s and not found_dev:
        attempt += 1
        rc_dev, devs = _run_fastboot(fb, ["devices"], timeout=4)
        pnp = _run_host([
            "powershell", "-NoProfile", "-Command",
            "Get-CimInstance Win32_PnPEntity | Where-Object { $_.DeviceID -like '*VID_18D1*' } | "
            "ForEach-Object { $_.Status + ' | ' + $_.Name + ' | ' + $_.DeviceID }"
        ], timeout=8)
        line = "[fb-probe #%d t=%.1fs] devices(rc=%d)=%r pnp=%s" % (attempt, time.time() - t0, rc_dev, devs, pnp)
        print(line)
        log_lines.append(line)
        # `fastboot devices` output format is "<serial>\tfastboot".
        dev_lines = [l.strip() for l in devs.splitlines() if l.strip()]
        found_dev = any(l.lower().endswith("fastboot") or "\tfastboot" in l.lower() for l in dev_lines)
        if found_dev:
            for gv in (["getvar", "product"], ["getvar", "serialno"], ["getvar", "all"]):
                rc_gv, r = _run_fastboot(fb, gv, timeout=8)
                l2 = "[fb %s] rc=%d %s" % (" ".join(gv), rc_gv, r)
                print(l2)
                log_lines.append(l2)
            break
        time.sleep(1.0)
    # Never leave a hung fastboot.exe process behind.
    _run_host(["powershell", "-NoProfile", "-Command",
               "Get-Process fastboot -ErrorAction SilentlyContinue | Stop-Process -Force"], timeout=8)
    out_dir = ROOT / "out" / "usb-logs"
    out_dir.mkdir(parents=True, exist_ok=True)
    p = out_dir / ("fastboot-probe-" + time.strftime("%Y%m%d-%H%M%S") + ".txt")
    p.write_text("\n".join(log_lines) + "\n", encoding="utf-8")
    print("[fb-probe] saved %s" % p)
    return found_dev


def fetch_pstore_and_decode(client, out_prefix=None):
    """Mount pstore on recovery and read console-ramoops zone (persistent_ram console).

    QEAF writes a valid persistent_ram header (sig 0x43474244, start 0, size DUMP_SIZE)
    plus the QEAFLOGD payload into physical 0xa1600000 (console zone start). The
    kernel ramoops driver saves that into old_log on boot, and pstore exposes it
    verbatim as `console-ramoops-0`.
    """
    exec_run(client, blkio_cmd("mkdir", PSTORE_DIR), timeout=10)
    rc, out, err = exec_run(client, blkio_cmd("mount", "pstore", PSTORE_DIR, "pstore"), timeout=10)
    # rc=16 (-EBUSY) is fine if already mounted.
    if rc not in (0, 16):
        print("[pstore] mount rc=%d err=%r (continuing to list)" % (rc, err[:120]))
    rc, out, err = exec_run(client, blkio_cmd("ls", PSTORE_DIR), timeout=15)
    names = [n for n in out.decode("utf-8", "replace").splitlines() if n.strip()]
    print("[pstore] files: %s" % names)
    console_names = sorted([n for n in names if n.startswith("console-ramoops")])
    if not console_names:
        raise RuntimeError("no console-ramoops file in %s (got %r) - did QEAF write valid sig?" % (PSTORE_DIR, names))
    path = PSTORE_DIR + "/" + console_names[0]
    rc, out, err = exec_run(client, blkio_cmd("cat", path), timeout=60)
    if rc != 0 or len(out) < 16:
        raise RuntimeError("cat %s failed rc=%d len=%d err=%r" % (path, rc, len(out), err[:120]))
    data = out[:DUMP_SIZE]
    print("[pstore] read %d bytes from %s (magic=%r)" % (len(out), path, data[:8]))
    if data[:8] == b"QEAFEXCP" and len(out) >= 64:
        # Emergency crash dump written by QEAF panic handler / exception vector
        # right before auto warm-reset to recovery.
        out_dir = ROOT / "out" / "usb-logs"
        out_dir.mkdir(parents=True, exist_ok=True)
        prefix = Path(out_prefix) if out_prefix else out_dir / ("qeaf-excp-" + time.strftime("%Y%m%d-%H%M%S"))
        prefix.with_suffix(".bin").write_bytes(out[:64])
        kind = struct.unpack_from("<I", out, 8)[0]
        line = struct.unpack_from("<I", out, 12)[0]
        esr, far, elr, sp = struct.unpack_from("<QQQQ", out, 16)
        report = (
            "QEAF CRASH RECORD (auto-reset to recovery OK)\n"
            "kind=%d (%s) source_line=%d\n"
            "ESR=0x%016x EC=0x%02x\nFAR=0x%016x\nELR=0x%016x\nSP =0x%016x\n"
            % (kind, "CPU exception" if kind == 1 else "Rust panic", line, esr, (esr >> 26) & 0x3f, far, elr, sp)
        )
        prefix.with_suffix(".txt").write_text(report, encoding="utf-8")
        print(report)
        return report
    if data[:8] != b"QEAFLOGD":
        # Save raw anyway for debugging header/layout mismatches.
        out_dir = ROOT / "out" / "usb-logs"
        out_dir.mkdir(parents=True, exist_ok=True)
        raw_path = out_dir / ("pstore-raw-" + time.strftime("%Y%m%d-%H%M%S") + ".bin")
        raw_path.write_bytes(out)
        raise RuntimeError("pstore console zone does not start with QEAFLOGD (got %r); raw saved to %s" % (data[:16], raw_path))
    return save_and_report(data, out_prefix, "qeaf-pstore-")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("probe")
    p_wait = sub.add_parser("wait-ssh")
    p_wait.add_argument("--timeout", type=float, default=120)
    p_fl = sub.add_parser("flash")
    p_fl.add_argument("image")
    sub.add_parser("clear-bcb")
    p_fe = sub.add_parser("fetch")
    p_fe.add_argument("--clear-bcb", action="store_true")
    p_fe.add_argument("--out", default=None)
    sub.add_parser("reboot")
    p_auto = sub.add_parser("auto")
    p_auto.add_argument("image")
    p_auto.add_argument("--ssh-timeout", type=float, default=150)
    sub.add_parser("fetch-pstore")
    p_ap = sub.add_parser("auto-pstore")
    p_ap.add_argument("image")
    p_ap.add_argument("--ssh-timeout", type=float, default=180)
    p_ap.add_argument("--out", default=None)
    p_ap.add_argument("--no-fb-probe", action="store_true")
    args = ap.parse_args()

    if args.cmd == "wait-ssh":
        c = wait_ssh(args.timeout)
        c.close()
        return

    c = wait_ssh(args.ssh_timeout if args.cmd in ("auto", "auto-pstore") else 15)
    try:
        if args.cmd == "probe":
            ensure_helper(c)
            print("helper OK on %s" % HOST)
            print("misc first 32B: %r" % read_block(c, MISC_DEV, 0, 32))
            head = read_block(c, BOOT_DEV, 0, 64)
            print("p76 first 16B: %s sha256(64B)=%s" % (head[:16].hex(), hashlib.sha256(head).hexdigest()))
        elif args.cmd == "flash":
            ensure_helper(c)
            flash_image(c, args.image)
        elif args.cmd == "clear-bcb":
            ensure_helper(c)
            clear_bcb(c)
        elif args.cmd == "fetch":
            ensure_helper(c)
            fetch_and_decode(c, args.out)
            if args.clear_bcb:
                clear_bcb(c)
        elif args.cmd == "reboot":
            reboot_normal(c)
        elif args.cmd == "auto":
            ensure_helper(c)
            assert_block_devices(c)
            clear_bcb(c)
            flash_image(c, args.image)
            clear_bcb(c)
            print("[auto] rebooting into QEAF (10 s USB observation window)...")
            reboot_normal(c)
            c.close()
            c = None
            # Give the phone time to drop RNDIS before polling SSH again.
            time.sleep(8)
            print("[auto] waiting for QEAF -> eMMC dump -> recovery reboot + SSH...")
            c = wait_ssh(args.ssh_timeout)
            ensure_helper(c)
            fetch_and_decode(c)
            clear_bcb(c)
            print("[auto] cycle complete; device is in clean recovery SSH (misc BCB cleared).")
        elif args.cmd == "fetch-pstore":
            ensure_helper(c)
            fetch_pstore_and_decode(c)
        elif args.cmd == "auto-pstore":
            ensure_helper(c)
            assert_block_devices(c)
            clear_bcb(c)
            flash_image(c, args.image)
            clear_bcb(c)
            print("[auto-pstore] rebooting into QEAF (20 s USB window -> pstore RAM -> PMIC warm reset to recovery)...")
            reboot_normal(c)
            c.close()
            c = None
            fb_log = []
            if not args.no_fb_probe:
                probe_fastboot_window(fb_log, total_wait_s=24.0)
            else:
                time.sleep(8)
            print("[auto-pstore] waiting for recovery SSH to return...")
            c = wait_ssh(args.ssh_timeout)
            ensure_helper(c)
            fetch_pstore_and_decode(c, args.out)
            misc32 = read_block(c, MISC_DEV, 0, 32)
            print("[auto-pstore] misc first 32B after QEAF run: %r" % misc32)
            print("[auto-pstore] cycle complete; device is back in clean recovery SSH.")
    finally:
        if c is not None:
            c.close()


if __name__ == "__main__":
    main()
