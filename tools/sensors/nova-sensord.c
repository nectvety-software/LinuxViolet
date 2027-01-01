/* nova-sensord.c - Native Qualcomm SSC/QMI sensor daemon over QRTR.
 *
 * Talks directly to ADSP SNS_CLIENT_SVC (QMI service 400) without Android
 * Bionic/libssc.  Handles SUID lookup, stream configuration, sensor events,
 * and device-orientation -> /opt/state/rotation for NovaLinux auto-rotate.
 *
 * Build (aarch64 musl static):
 *   aarch64-linux-musl-gcc -O2 -static -o nova-sensord nova-sensord.c
 *
 * Usage:
 *   nova-sensord probe
 *   nova-sensord lookup <data_type> [wire]
 *   nova-sensord stream <data_type> [hz]
 *   nova-sensord daemon [hz]
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef AF_QIPCRTR
#define AF_QIPCRTR 42
#endif
#define QRTR_PORT_CTRL 0xfffffffeu
#define QRTR_TYPE_NEW_SERVER 4
#define QRTR_TYPE_NEW_LOOKUP 10

#define SNS_SERVICE 400
#define QMI_MSG_REQ 0x20
#define QMI_MSG_IND 0x21
#define QMI_MSG_JUMBO_IND 0x22

#define SUID_LOOKUP_HI 0xABABABABABABABABULL
#define SUID_LOOKUP_LO 0xABABABABABABABABULL

#define MSGID_ERROR_EVENT 130
#define MSGID_SUID_REQ 512
#define MSGID_CONFIG 513
#define MSGID_DEVICE_ORIENT_EVENT 776
#define MSGID_SUID_EVENT 768
#define MSGID_SENSOR_EVENT 1025

#define STATE_DIR "/opt/state"
#define SENSOR_STATE_DIR "/opt/state/sensors"
#define AUTO_ROTATE_FILE "/opt/state/auto_rotate"
#define ORIENTATION_FILE "/opt/state/orientation"
#define ROTATION_FILE "/opt/state/rotation"
#define ROTATION_REQ_FILE "/opt/state/rotation_req"

struct sockaddr_qrtr {
    unsigned short sq_family;
    uint32_t sq_node;
    uint32_t sq_port;
};
struct qrtr_ctrl_pkt {
    uint32_t cmd, service, instance, node, port;
} __attribute__((packed));

/* ---- encoding variants for SNS protobuf across ADSP generations ----
 * bit0: suid fields as fixed64 (1) vs varint (0)
 * bit1: msg_id as fixed32 (1) vs varint (0)
 * bit2: include susp_config
 */
/* SM6150/violet libssc uses fixed64 suid + fixed32 msg_id => wire=3. */
static int g_wire = 7;
static int g_suid_flags = 1;  /* bit0=suid_lookup field2=1, bit1=field3=1 */
static int g_verbose = 0;
static int64_t g_lookup_ms = 4000;

typedef struct { uint8_t *p; size_t len, cap; } pb;
static void pb_uvarint(pb *b, uint64_t v) {
    if (b->len + 10 > b->cap) return;
    while (v >= 0x80) { b->p[b->len++] = (uint8_t)((v & 0x7f) | 0x80); v >>= 7; }
    b->p[b->len++] = (uint8_t)v;
}
static void pb_tag(pb *b, unsigned f, unsigned w) { pb_uvarint(b, ((uint64_t)f << 3) | w); }
static void pb_varint(pb *b, unsigned f, uint64_t v) { pb_tag(b, f, 0); pb_uvarint(b, v); }
static void pb_fixed32(pb *b, unsigned f, uint32_t v) {
    pb_tag(b, f, 5);
    if (b->len + 4 <= b->cap) { memcpy(b->p + b->len, &v, 4); b->len += 4; }
}
static void pb_fixed64(pb *b, unsigned f, uint64_t v) {
    pb_tag(b, f, 1);
    if (b->len + 8 <= b->cap) { memcpy(b->p + b->len, &v, 8); b->len += 8; }
}
static void pb_bytes(pb *b, unsigned f, const void *d, size_t n) {
    pb_tag(b, f, 2); pb_uvarint(b, n);
    if (b->len + n <= b->cap) { memcpy(b->p + b->len, d, n); b->len += n; }
}
static void pb_str(pb *b, unsigned f, const char *s) { pb_bytes(b, f, s, strlen(s)); }
static void pb_f32(pb *b, unsigned f, float v) {
    uint32_t u; memcpy(&u, &v, 4);
    pb_fixed32(b, f, u);
}
static void pb_suid(pb *b, uint64_t hi, uint64_t lo) {
    if (g_wire & 1) { pb_fixed64(b, 1, hi); pb_fixed64(b, 2, lo); }
    else { pb_varint(b, 1, hi); pb_varint(b, 2, lo); }
}
static size_t enc_suid_msg(uint8_t *out, size_t cap, uint64_t hi, uint64_t lo) {
    pb b = { out, 0, cap };
    pb_suid(&b, hi, lo);
    return b.len;
}

/* sns_client_request_msg {
 *   sns_std_suid suid = 1; uint32 msg_id = 2;
 *   sns_susp_config susp_config = 3; sns_std_request request = 4;
 * } */
static size_t enc_client_req(uint8_t *out, size_t cap, uint64_t hi, uint64_t lo,
                             uint32_t msg_id, const uint8_t *payload, size_t plen) {
    pb b = { out, 0, cap };
    uint8_t s[40]; size_t sl = enc_suid_msg(s, sizeof(s), hi, lo);
    pb_bytes(&b, 1, s, sl);
    if (g_wire & 2) pb_fixed32(&b, 2, msg_id);
    else pb_varint(&b, 2, msg_id);
    if (g_wire & 4) {
        uint8_t susp[16]; pb sb = { susp, 0, sizeof(susp) };
        pb_varint(&sb, 1, 1); pb_varint(&sb, 2, 0);
        pb_bytes(&b, 3, susp, sb.len);
    }
    if (payload && plen) {
        uint8_t req[1200]; pb rb = { req, 0, sizeof(req) };
        pb_bytes(&rb, 2, payload, plen);
        pb_bytes(&b, 4, req, rb.len);
    }
    return b.len;
}

/* ---- protobuf wire reader ---- */
typedef struct { const uint8_t *p; size_t len, pos; } rpb;
static int r_varint(rpb *r, uint64_t *v) {
    uint64_t x = 0; unsigned s = 0;
    while (r->pos < r->len) {
        uint8_t c = r->p[r->pos++];
        x |= (uint64_t)(c & 0x7f) << s;
        if (!(c & 0x80)) { *v = x; return 0; }
        s += 7;
        if (s > 63) return -1;
    }
    return -1;
}
static int r_field(rpb *r, unsigned *f, unsigned *w, uint64_t *v32,
                   const uint8_t **bytes, size_t *blen) {
    uint64_t k;
    if (r_varint(r, &k)) return -1;
    *f = (unsigned)(k >> 3); *w = (unsigned)(k & 7);
    *bytes = NULL; *blen = 0; *v32 = 0;
    if (*w == 0) return r_varint(r, v32);
    if (*w == 1) {
        if (r->pos + 8 > r->len) return -1;
        *bytes = r->p + r->pos; *blen = 8; r->pos += 8; return 0;
    }
    if (*w == 2) {
        uint64_t l;
        if (r_varint(r, &l) || l > r->len - r->pos) return -1;
        *bytes = r->p + r->pos; *blen = (size_t)l; r->pos += (size_t)l; return 0;
    }
    if (*w == 5) {
        if (r->pos + 4 > r->len) return -1;
        *bytes = r->p + r->pos; *blen = 4; r->pos += 4; return 0;
    }
    return -1;
}
static int pb_u32(const uint8_t *p, size_t n, uint32_t *out) {
    if (n == 4) { uint32_t v; memcpy(&v, p, 4); *out = v; return 0; }
    if (n <= 8) { uint64_t v = 0; memcpy(&v, p, n); *out = (uint32_t)v; return 0; }
    return -1;
}
static int pb_u64_any(const uint8_t *p, size_t n, unsigned w, uint64_t *out) {
    if (w == 0) {
        rpb r = { p, n, 0 };
        return r_varint(&r, out);
    }
    if (n == 8) { uint64_t v; memcpy(&v, p, 8); *out = v; return 0; }
    if (n == 4) { uint32_t v; memcpy(&v, p, 4); *out = v; return 0; }
    return -1;
}
static void hexdump(const char *tag, const uint8_t *d, size_t n) {
    fprintf(stderr, "%s (%zu):", tag, n);
    for (size_t i = 0; i < n && i < 160; i++) fprintf(stderr, " %02x", d[i]);
    fprintf(stderr, "\n");
}

static int64_t mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ---- QMI framing ---- */
static void qmi_hdr(uint8_t *out, uint8_t type, uint16_t txn, uint16_t msgid,
                    uint16_t len) {
    out[0] = type;
    out[1] = txn & 0xff; out[2] = txn >> 8;
    out[3] = msgid & 0xff; out[4] = msgid >> 8;
    out[5] = len & 0xff; out[6] = len >> 8;
}
static ssize_t qmi_send(int fd, const struct sockaddr_qrtr *dst, uint16_t txn,
                        const uint8_t *pdu, size_t plen) {
    uint8_t wire[2048];
    if (plen > 1900) return -1;
    uint16_t tlvl = (uint16_t)(plen + 2);
    wire[7] = 0x01;
    wire[8] = tlvl & 0xff; wire[9] = tlvl >> 8;
    wire[10] = plen & 0xff; wire[11] = plen >> 8;
    memcpy(wire + 12, pdu, plen);
    /* libssc appends optional TLV 0x10 = 1 on every SNS client request; ADSP
     * ignores the request (ack only) without it. */
    wire[12 + plen] = 0x10;
    wire[13 + plen] = 0x01; wire[14 + plen] = 0x00;
    wire[15 + plen] = 0x01;
    qmi_hdr(wire, 0x00, txn, QMI_MSG_REQ, (uint16_t)(tlvl + 3 + 4));
    if (g_verbose) hexdump("  QMI TX", wire, tlvl + 14);
    return sendto(fd, wire, tlvl + 14, 0,
                  (const struct sockaddr *)dst, sizeof(*dst));
}
struct qmi_tlv { uint8_t id; const uint8_t *data; uint16_t len; };
static int qmi_parse(const uint8_t *buf, size_t n, uint8_t *type, uint16_t *txn,
                     uint16_t *msgid, struct qmi_tlv *tlvs, int max_tlvs) {
    if (n < 7) return 0;
    *type = buf[0];
    *txn = (uint16_t)(buf[1] | (buf[2] << 8));
    *msgid = (uint16_t)(buf[3] | (buf[4] << 8));
    uint16_t blen = (uint16_t)(buf[5] | (buf[6] << 8));
    if (blen > n - 7) blen = (uint16_t)(n - 7);
    int nt = 0; size_t i = 7, end = 7 + blen;
    while (i + 3 <= end && nt < max_tlvs) {
        uint16_t l = (uint16_t)(buf[i + 1] | (buf[i + 2] << 8));
        if (i + 3 + l > end) break;
        tlvs[nt].id = buf[i];
        tlvs[nt].data = buf + i + 3;
        tlvs[nt].len = l;
        nt++;
        i += 3 + l;
    }
    return nt;
}
static const struct qmi_tlv *qmi_tlv(const struct qmi_tlv *t, int n, uint8_t id) {
    for (int i = 0; i < n; i++) if (t[i].id == id) return &t[i];
    return NULL;
}

static int qrtr_connect(int *fd_out, struct sockaddr_qrtr *dst_out) {
    int fd = socket(AF_QIPCRTR, SOCK_DGRAM, 0);
    if (fd < 0) { perror("socket"); return -1; }
    struct sockaddr_qrtr local = { AF_QIPCRTR, 0, 0 };
    socklen_t sl = sizeof(local);
    if (getsockname(fd, (struct sockaddr *)&local, &sl) < 0 ||
        bind(fd, (struct sockaddr *)&local, sizeof(local)) < 0) {
        perror("bind"); close(fd); return -1;
    }
    struct sockaddr_qrtr ctrl = { AF_QIPCRTR, 1, QRTR_PORT_CTRL };
    struct qrtr_ctrl_pkt lk = { QRTR_TYPE_NEW_LOOKUP, SNS_SERVICE, 0, 0, 0 };
    sendto(fd, &lk, sizeof(lk), 0, (struct sockaddr *)&ctrl, sizeof(ctrl));

    struct pollfd pfd = { fd, POLLIN, 0 };
    uint8_t buf[4096];
    for (;;) {
        int pr = poll(&pfd, 1, 3000);
        if (pr <= 0) break;
        struct sockaddr_qrtr from; socklen_t fl = sizeof(from);
        ssize_t n = recvfrom(fd, buf, sizeof(buf), 0,
                             (struct sockaddr *)&from, &fl);
        if (n < (ssize_t)sizeof(struct qrtr_ctrl_pkt)) continue;
        struct qrtr_ctrl_pkt *p = (struct qrtr_ctrl_pkt *)buf;
        if (p->cmd == QRTR_TYPE_NEW_SERVER && p->service == SNS_SERVICE) {
            dst_out->sq_family = AF_QIPCRTR;
            dst_out->sq_node = p->node;
            dst_out->sq_port = p->port;
            if (g_verbose)
                fprintf(stderr, "SNS server node=%u port=%u inst=0x%x\n",
                        p->node, p->port, p->instance);
            *fd_out = fd;
            return 0;
        }
    }
    fprintf(stderr, "SNS service %u not found on QRTR\n", SNS_SERVICE);
    close(fd);
    return -1;
}

/* ---- SNS event parsing ----
 * Indication TLV 2 holds [u16 count][sns_client_event_msg protobuf].
 * sns_client_event_msg { repeated sns_client_event event = 2; }
 * sns_client_event { uint32 msg_id = 1; bytes payload = 3; }
 */
typedef void (*event_cb)(uint32_t msg_id, const uint8_t *payload, size_t plen, void *ctx);
static void sns_dispatch_ind(const uint8_t *buf, size_t n, event_cb cb, void *ctx) {
    uint8_t type; uint16_t txn, msgid;
    struct qmi_tlv tlvs[16];
    int nt = qmi_parse(buf, n, &type, &txn, &msgid, tlvs, 16);
    if (type != 4 && type != 2) return;
    if (type == 2 && msgid != QMI_MSG_IND && msgid != QMI_MSG_JUMBO_IND) return;
    const struct qmi_tlv *t = qmi_tlv(tlvs, nt, 2);
    if (!t || t->len < 3) return;
    rpb top = { t->data + 2, (size_t)t->len - 2, 0 };
    while (top.pos < top.len) {
        unsigned f, w; uint64_t v; const uint8_t *d; size_t dl;
        if (r_field(&top, &f, &w, &v, &d, &dl)) break;
        if (f != 2 || w != 2) continue;
        rpb ev = { d, dl, 0 };
        uint32_t eid = 0; const uint8_t *pay = NULL; size_t paylen = 0;
        while (ev.pos < ev.len) {
            unsigned ef, ew; uint64_t ev32; const uint8_t *ed; size_t edl;
            if (r_field(&ev, &ef, &ew, &ev32, &ed, &edl)) break;
            if (ef == 1) pb_u32(ed, edl, &eid);
            else if (ef == 3 && ew == 2) { pay = ed; paylen = edl; }
        }
        if (eid && cb) cb(eid, pay ? pay : (const uint8_t *)"", paylen, ctx);
    }
}

struct suid_result {
    int found;
    uint64_t hi, lo;
    uint32_t err;
};
static void suid_event_cb(uint32_t msg_id, const uint8_t *p, size_t n, void *ctx) {
    struct suid_result *res = ctx;
    if (msg_id == MSGID_ERROR_EVENT) {
        if (res) res->err = 1;
        if (g_verbose) hexdump("  SUID ERROR", p, n);
        return;
    }
    if (msg_id != MSGID_SUID_EVENT) return;
    rpb r = { p, n, 0 };
    while (r.pos < n) {
        unsigned f, w; uint64_t v; const uint8_t *d; size_t dl;
        if (r_field(&r, &f, &w, &v, &d, &dl)) break;
        /* sns_suid_event: data_type = 1 (string), suid = 2 (repeated sns_std_suid) */
        if (f == 1 && w == 2 && g_verbose && dl > 0) {
            fprintf(stderr, "  suid_event data_type='%.*s'\n", (int)dl, d);
        }
        if (f == 2 && w == 2 && dl >= 8) {
            rpb s = { d, dl, 0 };
            uint64_t hi = 0, lo = 0;
            while (s.pos < dl) {
                unsigned sf, sw; uint64_t sv; const uint8_t *sd; size_t sdl;
                if (r_field(&s, &sf, &sw, &sv, &sd, &sdl)) break;
                if (sf == 1) pb_u64_any(sd, sdl, sw, &hi);
                else if (sf == 2) pb_u64_any(sd, sdl, sw, &lo);
            }
            if (hi || lo) {
                if (res) { res->hi = hi; res->lo = lo; res->found = 1; }
                if (g_verbose)
                    fprintf(stderr, "SUID=%016llx:%016llx\n",
                            (unsigned long long)hi, (unsigned long long)lo);
                return;
            }
        }
    }
}

static int sns_lookup(int fd, const struct sockaddr_qrtr *dst, const char *type,
                      uint64_t *hi, uint64_t *lo) {
    uint8_t inner[128], pdu[512], buf[8192];
    pb b = { inner, 0, sizeof(inner) };
    pb_str(&b, 1, type);
    if (g_suid_flags & 1) pb_varint(&b, 2, 1);
    pb_varint(&b, 3, (g_suid_flags & 2) ? 1 : 0);
    size_t plen = enc_client_req(pdu, sizeof(pdu), SUID_LOOKUP_HI,
                                 SUID_LOOKUP_LO, MSGID_SUID_REQ, inner, b.len);
    if (qmi_send(fd, dst, 1, pdu, plen) < 0) return -1;
    struct suid_result res = { 0, 0, 0, 0 };
    struct pollfd pfd = { fd, POLLIN, 0 };
    int64_t deadline = mono_ms() + g_lookup_ms;
    while (mono_ms() < deadline) {
        int pr = poll(&pfd, 1, 200);
        if (pr < 0) break;
        if (pr == 0) continue;
        struct sockaddr_qrtr from; socklen_t fl = sizeof(from);
        ssize_t n = recvfrom(fd, buf, sizeof(buf), 0,
                             (struct sockaddr *)&from, &fl);
        if (n <= 0) continue;
        if (g_verbose) hexdump("  RX", buf, (size_t)n);
        sns_dispatch_ind(buf, (size_t)n, suid_event_cb, &res);
        if (res.found) { *hi = res.hi; *lo = res.lo; return 0; }
        if (res.err) return -2;
    }
    return -3;
}

static int sns_config(int fd, const struct sockaddr_qrtr *dst,
                      uint64_t hi, uint64_t lo, float hz) {
    uint8_t cfg[32], pdu[512];
    pb cb = { cfg, 0, sizeof(cfg) };
    pb_f32(&cb, 1, hz);
    size_t plen = enc_client_req(pdu, sizeof(pdu), hi, lo, MSGID_CONFIG,
                                 cfg, cb.len);
    return (int)qmi_send(fd, dst, 2, pdu, plen);
}

static int read_state_int(const char *path, int def) {
    FILE *f = fopen(path, "r");
    if (!f) return def;
    int v = def;
    if (fscanf(f, "%d", &v) != 1) v = def;
    fclose(f);
    return v;
}
static void write_state(const char *path, const char *val) {
    FILE *f = fopen(path, "w");
    if (f) { fputs(val, f); fclose(f); }
}
static void write_state_int(const char *path, int v) {
    char b[32]; snprintf(b, sizeof(b), "%d\n", v);
    write_state(path, b);
}

/* ---- sensor event handlers ---- */
struct sensor_ctx {
    const char *name;
    int nsamples;
    float values[16];
    int nvalues;
    /* auto-rotate state */
    int stable_ticks;
    int last_deg;
    int64_t last_rot_ms;
};

static int read_auto_rotate(void) {
    return read_state_int(AUTO_ROTATE_FILE, 0);
}
/* Orientation policy matching tools/drives-rs drv-sensors/rotation.rs:
 * - flat phone (|gx| + |gy| < 250 mg ~= 2.45 m/s^2): hold (-1), never flip on noise
 * - dominant axis must beat the other by 1.30x: else diagonal hold (-1)
 * - gy >= 0 -> 0, gy < 0 -> 180, gx >= 0 -> 90, gx < 0 -> 270 */
static int accel_to_deg(const float *v) {
    if (!v) return -1;
    float ax = fabsf(v[0]), ay = fabsf(v[1]);
    if (ax + ay < 2.45f) return -1;
    if (ay >= ax * 1.30f) return v[1] >= 0.0f ? 0 : 180;
    if (ax >= ay * 1.30f) return v[0] >= 0.0f ? 90 : 270;
    return -1;
}
static void apply_rotation(struct sensor_ctx *c, int deg) {
    if (deg < 0) return; /* flat or diagonal: hold current orientation */
    if (!read_auto_rotate()) { c->stable_ticks = 0; return; }
    deg = ((deg % 360) + 360) % 360;
    int cur = read_state_int(ROTATION_FILE, deg);
    if (cur == deg) { c->stable_ticks = 0; c->last_deg = deg; return; }
    if (c->last_deg == deg) c->stable_ticks++;
    else { c->last_deg = deg; c->stable_ticks = 1; }
    /* Require 6 consecutive consistent readings (~0.3s at 20 Hz accel). */
    if (c->stable_ticks < 6) return;
    int64_t now = mono_ms();
    if (now - c->last_rot_ms < 1500) return;
    c->last_rot_ms = now;
    c->stable_ticks = 0;
    write_state_int(ROTATION_REQ_FILE, deg);
    fprintf(stderr, "auto-rotate: %s -> %d deg (cur=%d)\n", c->name, deg, cur);
}

static void sensor_event_cb(uint32_t msg_id, const uint8_t *p, size_t n, void *ctx) {
    struct sensor_ctx *c = ctx;
    if (msg_id == MSGID_ERROR_EVENT) {
        fprintf(stderr, "%s: ERROR event ", c->name);
        hexdump("", p, n);
        return;
    }
    if (msg_id != MSGID_SENSOR_EVENT && msg_id != MSGID_DEVICE_ORIENT_EVENT) return;
    rpb r = { p, n, 0 };
    float vals[32]; int nv = 0;
    while (r.pos < n && nv < 32) {
        unsigned f, w; uint64_t v; const uint8_t *d; size_t dl;
        if (r_field(&r, &f, &w, &v, &d, &dl)) break;
        if (f == 1 && w == 5 && dl == 4) {
            uint32_t u; memcpy(&u, d, 4);
            float fv; memcpy(&fv, &u, 4);
            vals[nv++] = fv;
        }
    }
    if (nv <= 0) return;
    c->nsamples++;
    c->nvalues = nv;
    memcpy(c->values, vals, (size_t)nv * sizeof(float));
    char line[512]; size_t off = 0;
    off += (size_t)snprintf(line + off, sizeof(line) - off, "%lld",
                            (long long)mono_ms());
    for (int i = 0; i < nv && off + 24 < sizeof(line); i++)
        off += (size_t)snprintf(line + off, sizeof(line) - off, " %.4f", vals[i]);
    off += (size_t)snprintf(line + off, sizeof(line) - off, "\n");
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", SENSOR_STATE_DIR, c->name);
    write_state(path, line);
    if (c->nsamples <= 5 || c->nsamples % 50 == 0)
        fprintf(stderr, "%s[%d]:%s", c->name, c->nsamples, line);
    if (!strcmp(c->name, "ambient_light")) {
        int lux = (int)(vals[0] + 0.5f);
        if (lux >= 0) write_state_int("/opt/state/ambient_lux", lux);
    }
    if (!strcmp(c->name, "accel")) {
        int deg = accel_to_deg(vals);
        if (deg >= 0) write_state_int(ORIENTATION_FILE, deg);
        apply_rotation(c, deg);
    }
}

/* ---- CLI ---- */
static void usage(void) {
    fprintf(stderr,
            "usage: nova-sensord probe | lookup <type> [wire] | "
            "stream <type> [hz] | daemon [hz]\n"
            "  daemon streams accel/gyro/ambient_light/proximity into /opt/state/sensors/*\n");
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    if (argc < 2) { usage(); return 1; }
    const char *cmd = argv[1];
    int fd; struct sockaddr_qrtr dst;
    if (!strcmp(cmd, "probe")) { g_verbose = 0; g_lookup_ms = 1200; }
    else if (!strcmp(cmd, "daemon")) g_verbose = 1;
    if (qrtr_connect(&fd, &dst) < 0) return 2;

    if (!strcmp(cmd, "probe")) {
        static const char *types[] = {
            "accel", "gyro", "proximity", "ambient_light", "device_orient",
            "mag", "step_detect", "motion_detect", "resampler"
        };
        static const int wires[] = { 3, 7, 1, 5, 0, 2, 4, 6 };
        int found_wire = -1, found_flags = -1;
        for (unsigned wi = 0; wi < sizeof(wires) / sizeof(wires[0]) && found_wire < 0; wi++) {
            for (int f = 0; f < 4 && found_wire < 0; f++) {
                g_wire = wires[wi]; g_suid_flags = f;
                uint64_t hi = 0, lo = 0;
                fprintf(stderr, "=== wire=%d flags=%d ===\n", g_wire, f);
                int rc = sns_lookup(fd, &dst, "accel", &hi, &lo);
                fprintf(stderr, "  accel rc=%d suid=%016llx:%016llx\n",
                        rc, (unsigned long long)hi, (unsigned long long)lo);
                if (rc == 0) { found_wire = g_wire; found_flags = f; }
            }
        }
        if (found_wire >= 0) {
            fprintf(stderr, "WORKING wire=%d flags=%d\n", found_wire, found_flags);
            for (unsigned i = 1; i < sizeof(types) / sizeof(types[0]); i++) {
                uint64_t hi = 0, lo = 0;
                int rc = sns_lookup(fd, &dst, types[i], &hi, &lo);
                fprintf(stderr, "  %-16s rc=%d suid=%016llx:%016llx\n",
                        types[i], rc, (unsigned long long)hi, (unsigned long long)lo);
            }
        }
        close(fd);
        return 0;
    }
    if (!strcmp(cmd, "scan")) {
        int ufd = socket(AF_QIPCRTR, SOCK_DGRAM, 0);
        struct sockaddr_qrtr ctrl = { AF_QIPCRTR, 1, QRTR_PORT_CTRL };
        struct qrtr_ctrl_pkt lk = { QRTR_TYPE_NEW_LOOKUP, 0, 0, 0, 0 };
        sendto(ufd, &lk, sizeof(lk), 0, (struct sockaddr *)&ctrl, sizeof(ctrl));
        struct pollfd pfd = { ufd, POLLIN, 0 };
        uint8_t buf[4096];
        int64_t end = mono_ms() + 3000;
        while (mono_ms() < end) {
            int pr = poll(&pfd, 1, 200);
            if (pr <= 0) continue;
            struct sockaddr_qrtr from; socklen_t fl = sizeof(from);
            ssize_t n = recvfrom(ufd, buf, sizeof(buf), 0, (struct sockaddr *)&from, &fl);
            if (n < 20) continue;
            struct qrtr_ctrl_pkt *p = (struct qrtr_ctrl_pkt *)buf;
            if (p->cmd == QRTR_TYPE_NEW_SERVER && p->service != 4097)
                fprintf(stderr, "NEW_SERVER svc=%u inst=%u srv_node=%u srv_port=%u from_node=%u from_port=%u\n",
                        p->service, p->instance, p->node, p->port, from.sq_node, from.sq_port);
            else
                fprintf(stderr, "CTRL cmd=%u from node=%u port=%u\n", p->cmd, from.sq_node, from.sq_port);
        }
        close(ufd);
        return 0;
    }
    if (!strcmp(cmd, "unbound")) {
        int ufd = socket(AF_QIPCRTR, SOCK_DGRAM, 0);
        struct sockaddr_qrtr l = {0}, ctrl = { AF_QIPCRTR, 1, QRTR_PORT_CTRL };
        socklen_t sl = sizeof(l);
        getsockname(ufd, (struct sockaddr *)&l, &sl);
        fprintf(stderr, "before send: node=%u port=%u\n", l.sq_node, l.sq_port);
        struct qrtr_ctrl_pkt lk = { QRTR_TYPE_NEW_LOOKUP, 400, 0, 0, 0 };
        ssize_t sr = sendto(ufd, &lk, sizeof(lk), 0, (struct sockaddr *)&ctrl, sizeof(ctrl));
        getsockname(ufd, (struct sockaddr *)&l, &sl);
        fprintf(stderr, "after send sr=%zd local node=%u port=%u\n", sr, l.sq_node, l.sq_port);
        struct pollfd pfd = { ufd, POLLIN, 0 };
        uint8_t buf[4096];
        for (int i = 0; i < 10; i++) {
            int pr = poll(&pfd, 1, 500);
            fprintf(stderr, "poll[%d]=%d\n", i, pr);
            if (pr > 0) {
                struct sockaddr_qrtr from; socklen_t fl = sizeof(from);
                ssize_t n = recvfrom(ufd, buf, sizeof(buf), 0, (struct sockaddr *)&from, &fl);
                fprintf(stderr, "  recv n=%zd from node=%u port=%u\n", n, from.sq_node, from.sq_port);
                if (n >= 20) {
                    struct qrtr_ctrl_pkt *p = (struct qrtr_ctrl_pkt *)buf;
                    fprintf(stderr, "  cmd=%u svc=%u inst=%u node=%u port=%u\n",
                            p->cmd, p->service, p->instance, p->node, p->port);
                }
            }
        }
        close(ufd);
        return 0;
    }
    if (!strcmp(cmd, "all")) {
        g_verbose = 1;
        uint8_t pdu[512], buf[8192];
        size_t plen = enc_client_req(pdu, sizeof(pdu), SUID_LOOKUP_HI,
                                     SUID_LOOKUP_LO, MSGID_SUID_REQ, NULL, 0);
        qmi_send(fd, &dst, 1, pdu, plen);
        struct pollfd pfd = { fd, POLLIN, 0 };
        int64_t deadline = mono_ms() + 4000;
        while (mono_ms() < deadline) {
            int pr = poll(&pfd, 1, 200);
            if (pr <= 0) continue;
            struct sockaddr_qrtr from; socklen_t fl = sizeof(from);
            ssize_t n = recvfrom(fd, buf, sizeof(buf), 0,
                                 (struct sockaddr *)&from, &fl);
            if (n > 0) { fprintf(stderr, "RX %zd from node=%u port=%u\n", n, from.sq_node, from.sq_port);
                         hexdump("  ", buf, (size_t)n);
                         sns_dispatch_ind(buf, (size_t)n, suid_event_cb, NULL); }
        }
        close(fd);
        return 0;
    }
    if (!strcmp(cmd, "lookup")) {
        if (argc < 3) { usage(); return 1; }
        if (argc > 3) g_wire = atoi(argv[3]);
        g_verbose = 1;
        uint64_t hi = 0, lo = 0;
        int rc = sns_lookup(fd, &dst, argv[2], &hi, &lo);
        fprintf(stderr, "lookup %s rc=%d suid=%016llx:%016llx\n",
                argv[2], rc, (unsigned long long)hi, (unsigned long long)lo);
        close(fd);
        return rc == 0 ? 0 : 1;
    }
    if (!strcmp(cmd, "stream") || !strcmp(cmd, "daemon")) {
        float hz;
        mkdir(SENSOR_STATE_DIR, 0755);
        const char *types[8];
        int ntypes = 0;
        if (!strcmp(cmd, "stream")) {
            types[ntypes++] = argc > 2 ? argv[2] : "accel";
            hz = argc > 3 ? (float)atof(argv[3]) : 20.0f;
        } else {
            hz = argc > 2 ? (float)atof(argv[2]) : 10.0f;
            types[ntypes++] = "accel";
            types[ntypes++] = "gyro";
            types[ntypes++] = "ambient_light";
            types[ntypes++] = "proximity";
        }
        if (hz <= 0 || hz > 200) hz = 10.0f;
        uint64_t hi[8] = {0}, lo[8] = {0};
        struct sensor_ctx ctx[8];
        memset(ctx, 0, sizeof(ctx));
        for (int i = 0; i < ntypes; i++) {
            int rc = sns_lookup(fd, &dst, types[i], &hi[i], &lo[i]);
            fprintf(stderr, "lookup %-16s rc=%d suid=%016llx:%016llx\n",
                    types[i], rc, (unsigned long long)hi[i], (unsigned long long)lo[i]);
            if (rc == 0) {
                ctx[i].name = types[i];
                ctx[i].last_deg = -1;
                sns_config(fd, &dst, hi[i], lo[i], hz);
            }
        }
        struct pollfd pfd = { fd, POLLIN, 0 };
        uint8_t buf[16384];
        int logged_pkts = 0;
        for (;;) {
            int pr = poll(&pfd, 1, 1000);
            if (pr < 0) { if (errno == EINTR) continue; break; }
            if (pr == 0) continue;
            struct sockaddr_qrtr from; socklen_t fl = sizeof(from);
            ssize_t n = recvfrom(fd, buf, sizeof(buf), 0,
                                 (struct sockaddr *)&from, &fl);
            if (n <= 0) continue;
            uint8_t type; uint16_t txn, msgid;
            struct qmi_tlv tlvs[16];
            int nt = qmi_parse(buf, (size_t)n, &type, &txn, &msgid, tlvs, 16);
            if (type != 4 && type != 2) continue;
            if (type == 2 && msgid != QMI_MSG_IND && msgid != QMI_MSG_JUMBO_IND)
                continue;
            const struct qmi_tlv *t = qmi_tlv(tlvs, nt, 2);
            if (!t || t->len < 3) continue;
            if (logged_pkts < 25 && g_verbose) {
                fprintf(stderr, "STREAM RX type=%u msgid=0x%x", type, msgid);
                hexdump("", buf, (size_t)n);
                logged_pkts++;
            }
            rpb top = { t->data + 2, (size_t)t->len - 2, 0 };
            uint64_t ev_hi = 0, ev_lo = 0;
            int have_suid = 0;
            while (top.pos < top.len) {
                unsigned f, w; uint64_t v; const uint8_t *d; size_t dl;
                if (r_field(&top, &f, &w, &v, &d, &dl)) break;
                if (f == 1 && w == 2) {
                    /* sns_client_event_msg.suid = sns_std_suid: field1=hi, field2=lo */
                    rpb sr = { d, dl, 0 };
                    while (sr.pos < dl) {
                        unsigned sf, sw; uint64_t sv; const uint8_t *sd; size_t sdl;
                        if (r_field(&sr, &sf, &sw, &sv, &sd, &sdl)) break;
                        if (sf == 1) pb_u64_any(sd, sdl, sw, &ev_hi);
                        else if (sf == 2) pb_u64_any(sd, sdl, sw, &ev_lo);
                    }
                    have_suid = (ev_hi != 0 || ev_lo != 0);
                } else if (f == 2 && w == 2) {
                    rpb ev = { d, dl, 0 };
                    uint32_t eid = 0; const uint8_t *pay = NULL; size_t paylen = 0;
                    while (ev.pos < ev.len) {
                        unsigned ef, ew; uint64_t ev32; const uint8_t *ed; size_t edl;
                        if (r_field(&ev, &ef, &ew, &ev32, &ed, &edl)) break;
                        if (ef == 1) pb_u32(ed, edl, &eid);
                        else if (ef == 3 && ew == 2) { pay = ed; paylen = edl; }
                    }
                    if (!eid) continue;
                    if (eid == MSGID_SUID_EVENT) continue;
                    int matched = -1;
                    for (int i = 0; i < ntypes; i++) {
                        if (!hi[i] && !lo[i]) continue;
                        if (have_suid && ev_hi == hi[i] && ev_lo == lo[i]) {
                            matched = i; break;
                        }
                    }
                    if (matched >= 0) {
                        sensor_event_cb(eid, pay ? pay : (const uint8_t *)"",
                                        paylen, &ctx[matched]);
                    } else if (ntypes == 1) {
                        sensor_event_cb(eid, pay ? pay : (const uint8_t *)"",
                                        paylen, &ctx[0]);
                    }
                }
            }
        }
        close(fd);
        return 0;
    }
    usage();
    close(fd);
    return 1;
}
