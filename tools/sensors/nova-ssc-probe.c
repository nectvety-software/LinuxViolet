/* NovaLinux Qualcomm SSC/QMI sensor probe (Bionic arm64).
 *
 * Talks to ADSP sensor_pd over QRTR/QMI using Qualcomm's QMI CCI library
 * and the SNS_CLIENT_SVC service object exported by libssc.so.
 * Raw protobuf wire encoding avoids any C++/protobuf ABI coupling.
 */
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <errno.h>

typedef void *qmi_idl_service_object_type;
typedef void *qmi_client_type;
typedef uint32_t qmi_service_instance;
typedef int qmi_client_error_type;

#define QMI_CLIENT_INSTANCE_ANY 0xFFFF

/* Opaque, generously sized Bionic QMI OS params (pthread cond/mutex + sig). */
typedef struct { uint64_t opaque[64]; } nova_qmi_os_params;

typedef void (*qmi_client_ind_cb)(qmi_client_type, unsigned int,
                                  void *, int, void *);
typedef void (*qmi_client_notify_cb)(qmi_client_type, int, void *);

extern qmi_idl_service_object_type SNS_CLIENT_SVC_get_service_object_internal_v01(
    int major, int minor, int revision);
extern qmi_client_error_type qmi_idl_get_service_id(qmi_idl_service_object_type,
                                                    uint32_t *);
extern qmi_client_error_type qmi_idl_get_message_c_struct_len(
    qmi_idl_service_object_type, unsigned int, unsigned int, uint32_t *);
extern qmi_client_error_type qmi_idl_message_encode(
    qmi_idl_service_object_type, unsigned int, unsigned int, const void *,
    uint32_t, void *, uint32_t, uint32_t *);
extern qmi_client_error_type qmi_cci_os_signal_wait(nova_qmi_os_params *,
                                                    unsigned int);
extern qmi_client_error_type qmi_client_notifier_init(qmi_idl_service_object_type,
                                                      nova_qmi_os_params *,
                                                      qmi_client_type *);
extern qmi_client_error_type qmi_client_register_notify_cb(qmi_client_type,
                                                           qmi_client_notify_cb,
                                                           int, void *);
extern qmi_client_error_type qmi_client_init(qmi_idl_service_object_type,
                                             qmi_service_instance,
                                             qmi_client_ind_cb, void *,
                                             nova_qmi_os_params *,
                                             qmi_client_type *);
extern qmi_client_error_type qmi_client_send_raw_msg_sync(qmi_client_type,
                                                          unsigned int,
                                                          void *, int,
                                                          void *, int, int *);
extern qmi_client_error_type qmi_client_release(qmi_client_type);
extern void qmi_fw_cci_init(void);
extern int qmi_cci_debug_level;

/* ---- minimal protobuf wire encoder ---- */
typedef struct { uint8_t *p; size_t len, cap; } pb;

static void pb_uvarint(pb *b, uint64_t v) {
    if (b->len + 10 > b->cap) return;
    while (v >= 0x80) { b->p[b->len++] = (uint8_t)((v & 0x7f) | 0x80); v >>= 7; }
    b->p[b->len++] = (uint8_t)v;
}
static void pb_tag(pb *b, unsigned f, unsigned w) { pb_uvarint(b, ((uint64_t)f << 3) | w); }
static void pb_bytes(pb *b, unsigned f, const void *d, size_t n) {
    pb_tag(b, f, 2); pb_uvarint(b, n);
    if (b->len + n <= b->cap) { memcpy(b->p + b->len, d, n); b->len += n; }
}
static void pb_str(pb *b, unsigned f, const char *s) { pb_bytes(b, f, s, strlen(s)); }
static void pb_u64(pb *b, unsigned f, uint64_t v) { pb_tag(b, f, 0); pb_uvarint(b, v); }
static void pb_f32(pb *b, unsigned f, float v) {
    uint32_t u; memcpy(&u, &v, 4);
    pb_tag(b, f, 5);
    if (b->len + 4 <= b->cap) { memcpy(b->p + b->len, &u, 4); b->len += 4; }
}
/* sns_std_suid { uint64 suid_low=1; uint64 suid_high=2; } */
static size_t enc_suid(uint8_t *out, size_t cap, uint64_t lo, uint64_t hi) {
    pb b = { out, 0, cap };
    if (lo) pb_u64(&b, 1, lo);
    if (hi) pb_u64(&b, 2, hi);
    return b.len;
}
/* sns_client_request_msg {
 *   sns_std_suid suid = 1; uint32 msg_id = 2;
 *   suspend_config susp_config = 3; sns_std_request request = 4;
 * } */
static size_t enc_client_req(uint8_t *out, size_t cap, uint64_t suid_lo,
                             uint64_t suid_hi, uint32_t msg_id,
                             const uint8_t *std_req, size_t std_req_len) {
    pb b = { out, 0, cap };
    uint8_t s[32]; size_t sl = enc_suid(s, sizeof(s), suid_lo, suid_hi);
    pb_bytes(&b, 1, s, sl);
    pb_u64(&b, 2, msg_id);
    if (std_req && std_req_len) pb_bytes(&b, 4, std_req, std_req_len);
    return b.len;
}
/* sns_suid_req { repeated string data_type = 1; bool register_updates = 2; } */
static size_t enc_suid_req(uint8_t *out, size_t cap, const char *type) {
    pb b = { out, 0, cap };
    pb_str(&b, 1, type);
    return b.len;
}
/* sns_std_request { batching = 1; bytes payload = 2; bool is_passive = 3; } */
static size_t enc_std_req(uint8_t *out, size_t cap, const uint8_t *payload,
                          size_t plen) {
    pb b = { out, 0, cap };
    pb_bytes(&b, 2, payload, plen);
    return b.len;
}
/* sns_std_sensor_config { float sample_rate = 1; } */
static size_t enc_sensor_cfg(uint8_t *out, size_t cap, float hz) {
    pb b = { out, 0, cap };
    pb_f32(&b, 1, hz);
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
static int r_bytes(rpb *r, const uint8_t **d, size_t *n) {
    uint64_t l;
    if (r_varint(r, &l) || l > r->len - r->pos) return -1;
    *d = r->p + r->pos; *n = (size_t)l; r->pos += (size_t)l;
    return 0;
}
static void hexdump(const char *tag, const uint8_t *d, size_t n) {
    fprintf(stderr, "%s (%zu):", tag, n);
    for (size_t i = 0; i < n && i < 128; i++) fprintf(stderr, " %02x", d[i]);
    fprintf(stderr, "\n");
}

static void decode_sns_client_event(const uint8_t *d, size_t n) {
    rpb r = { d, n, 0 };
    uint64_t suid_lo = 0, suid_hi = 0;
    while (r.pos < n) {
        uint64_t k; if (r_varint(&r, &k)) break;
        unsigned f = k >> 3, w = k & 7;
        if (f == 1 && w == 2) {
            const uint8_t *sd; size_t sn;
            if (r_bytes(&r, &sd, &sn)) return;
            rpb sr = { sd, sn, 0 };
            while (sr.pos < sn) {
                uint64_t sk; if (r_varint(&sr, &sk)) break;
                unsigned sf = sk >> 3, sw = sk & 7;
                if (sw == 0) { uint64_t v; if (r_varint(&sr, &v)) break;
                    if (sf == 1) suid_lo = v; else if (sf == 2) suid_hi = v;
                } else if (sw == 2) { const uint8_t *t; size_t tn; if (r_bytes(&sr, &t, &tn)) break; }
                else if (sw == 5) sr.pos += 4;
                else if (sw == 1) sr.pos += 8;
                else return;
            }
        } else if (f == 2 && w == 2) {
            const uint8_t *ed; size_t en;
            if (r_bytes(&r, &ed, &en)) return;
            rpb er = { ed, en, 0 };
            uint32_t msg_id = 0;
            const uint8_t *payload = NULL; size_t plen = 0;
            while (er.pos < en) {
                uint64_t ek; if (r_varint(&er, &ek)) break;
                unsigned ef = ek >> 3, ew = ek & 7;
                if (ef == 1 && ew == 0) { uint64_t v; if (r_varint(&er, &v)) break; msg_id = (uint32_t)v; }
                else if (ef == 3 && ew == 2) { if (r_bytes(&er, &payload, &plen)) break; }
                else if (ew == 0) { uint64_t v; if (r_varint(&er, &v)) break; }
                else if (ew == 2) { const uint8_t *t; size_t tn; if (r_bytes(&er, &t, &tn)) break; }
                else if (ew == 5) er.pos += 4;
                else if (ew == 1) er.pos += 8;
                else return;
            }
            fprintf(stderr, "SNS event suid=%llx:%llx msg_id=%u payload_len=%zu\n",
                    (unsigned long long)suid_hi, (unsigned long long)suid_lo,
                    msg_id, plen);
            if (msg_id == 768 || msg_id == 128) hexdump("  payload", payload ? payload : (const uint8_t *)"", plen);
            if (msg_id == 1025 && plen >= 12) { /* sns_std_sensor_event: repeated float data = 1 */
                rpb pr = { payload, plen, 0 };
                float vals[16]; int nv = 0;
                while (pr.pos < plen && nv < 16) {
                    uint64_t k; if (r_varint(&pr, &k)) break;
                    unsigned pf = k >> 3, pw = k & 7;
                    if (pf == 1 && pw == 5 && pr.pos + 4 <= plen) {
                        uint32_t u; memcpy(&u, payload + pr.pos, 4); pr.pos += 4;
                        float f; memcpy(&f, &u, 4); vals[nv++] = f;
                    } else if (pf == 1 && pw == 2) { const uint8_t *t; size_t tn; if (r_bytes(&pr, &t, &tn)) break; }
                    else if (pw == 0) { uint64_t v; if (r_varint(&pr, &v)) break; }
                    else if (pw == 2) { const uint8_t *t; size_t tn; if (r_bytes(&pr, &t, &tn)) break; }
                    else if (pw == 5) pr.pos += 4;
                    else if (pw == 1) pr.pos += 8;
                    else break;
                }
                fprintf(stderr, "  SENSOR_DATA n=%d:", nv);
                for (int i = 0; i < nv; i++) fprintf(stderr, " %.4f", vals[i]);
                fprintf(stderr, "\n");
            }
        } else if (w == 0) { uint64_t v; if (r_varint(&r, &v)) break; }
        else if (w == 2) { const uint8_t *t; size_t tn; if (r_bytes(&r, &t, &tn)) break; }
        else if (w == 5) r.pos += 4;
        else if (w == 1) r.pos += 8;
        else return;
    }
}

static void ind_cb(qmi_client_type h, unsigned int msg_id, void *buf,
                   int len, void *data) {
    (void)h; (void)data;
    fprintf(stderr, "IND msg_id=%u len=%d\n", msg_id, len);
    if (buf && len > 0) decode_sns_client_event((const uint8_t *)buf, (size_t)len);
}
static void notify_cb(qmi_client_type h, int ev, void *data) {
    (void)h; (void)ev; (void)data;
    fprintf(stderr, "QMI notify event=%d\n", ev);
}

int main(int argc, char **argv) {
    fprintf(stderr, "nova-ssc-probe starting (argc=%d)\n", argc);
    qmi_idl_service_object_type obj = SNS_CLIENT_SVC_get_service_object_internal_v01(1, 2, 6);
    fprintf(stderr, "service_obj=%p\n", obj);
    if (!obj) return 1;
    uint32_t svc_id = 0;
    int rc = qmi_idl_get_service_id(obj, &svc_id);
    fprintf(stderr, "qmi_idl_get_service_id rc=%d svc_id=0x%x (%u)\n", rc, svc_id, svc_id);
    for (unsigned a = 0; a < 8; a++) {
        for (unsigned b = 0; b < 8; b++) {
            uint32_t clen = 0;
            rc = qmi_idl_get_message_c_struct_len(obj, a, b, &clen);
            if (rc == 0 && clen)
                fprintf(stderr, "IDL a=%u b=%u len=%u\n", a, b, clen);
        }
    }
    for (unsigned id = 0; id < 0x80; id++) {
        uint32_t clen = 0;
        for (unsigned dir = 0; dir < 4; dir++) {
            rc = qmi_idl_get_message_c_struct_len(obj, dir, id, &clen);
            if (rc == 0 && clen)
                fprintf(stderr, "IDL dir=%u id=0x%x len=%u\n", dir, id, clen);
        }
    }
    {
        uint8_t cbuf[1016], wire[2048];
        memset(cbuf, 0, sizeof(cbuf));
        uint8_t inner[128], std_req[256];
        pb sr = { inner, 0, sizeof(inner) };
        pb_str(&sr, 1, "accel");
        size_t slen = enc_std_req(std_req, sizeof(std_req), inner, sr.len);
        size_t plen = enc_client_req(cbuf + 4, sizeof(cbuf) - 4, 0, 0, 512,
                                     std_req, slen);
        fprintf(stderr, "c_struct pdu_len=%zu\n", plen);
        for (int variant = 0; variant < 2; variant++) {
            uint32_t hdr = variant ? (uint32_t)plen : 0;
            memcpy(cbuf, &hdr, 4);
            uint32_t wlen = 0;
            int erc = qmi_idl_message_encode(obj, 0, 0x20, cbuf, 1008,
                                             wire, sizeof(wire), &wlen);
            fprintf(stderr, "qmi_idl_message_encode variant=%d rc=%d wlen=%u\n",
                    variant, erc, wlen);
            hexdump("  encoded", wire, wlen);
        }
    }

    qmi_cci_debug_level = 6;
    fprintf(stderr, "calling qmi_fw_cci_init\n");
    qmi_fw_cci_init();
    fprintf(stderr, "calling qmi_client_notifier_init\n");
    nova_qmi_os_params np; memset(&np, 0, sizeof(np));
    qmi_client_type notifier = NULL;
    rc = qmi_client_notifier_init(obj, &np, &notifier);
    fprintf(stderr, "notifier_init rc=%d handle=%p\n", rc, notifier);
    if (rc) return 2;
    rc = qmi_client_register_notify_cb(notifier, notify_cb, 0, NULL);
    fprintf(stderr, "register_notify_cb rc=%d\n", rc);

    /* Wait for ADSP SNS service to appear over QRTR */
    for (int i = 0; i < 12; i++) {
        rc = qmi_cci_os_signal_wait(&np, 500);
        fprintf(stderr, "signal_wait[%d] rc=%d\n", i, rc);
        if (rc == 0) break;
    }

    nova_qmi_os_params cp; memset(&cp, 0, sizeof(cp));
    qmi_client_type client = NULL;
    rc = qmi_client_init(obj, QMI_CLIENT_INSTANCE_ANY, ind_cb, NULL, &cp, &client);
    fprintf(stderr, "qmi_client_init rc=%d handle=%p\n", rc, client);
    if (rc) return 3;

    /* SUID lookup request: destination SUID 0 (well-known SNS SUID service) */
    const char *types[] = { "accel", "gyro", "proximity", "ambient_light" };
    for (unsigned t = 0; t < sizeof(types)/sizeof(types[0]); t++) {
        uint8_t inner[128], outer[256], resp[4096];
        size_t il = enc_suid_req(inner, sizeof(inner), types[t]);
        size_t ol = enc_client_req(outer, sizeof(outer), 0, 0, 512, inner, il);
        int rlen = 0;
        rc = qmi_client_send_raw_msg_sync(client, 0, outer, (int)ol,
                                          resp, sizeof(resp), &rlen);
        fprintf(stderr, "suid_req[%s] rc=%d resp_len=%d\n", types[t], rc, rlen);
        if (rlen > 0) hexdump("  resp", resp, (size_t)rlen);
    }
    sleep(3);
    qmi_client_release(client);
    qmi_client_release(notifier);
    return 0;
}
