/* Direct QRTR/QMI probe of Qualcomm ADSP SNS service (svc=400).
 * Native musl build, no Android/Bionic runtime required.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef AF_QIPCRTR
#define AF_QIPCRTR 42
#endif
#define QRTR_PORT_CTRL 0xfffffffeu
#define QRTR_TYPE_NEW_SERVER 4
#define QRTR_TYPE_NEW_LOOKUP 10

struct sockaddr_qrtr {
    unsigned short sq_family;
    uint32_t sq_node;
    uint32_t sq_port;
};
struct qrtr_ctrl_pkt {
    uint32_t cmd;
    uint32_t service, instance, node, port;
} __attribute__((packed));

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
static size_t enc_std_req(uint8_t *out, size_t cap, const uint8_t *payload,
                          size_t plen) {
    pb b = { out, 0, cap };
    pb_bytes(&b, 2, payload, plen);
    return b.len;
}
static size_t enc_suid(uint8_t *out, size_t cap, uint64_t lo, uint64_t hi) {
    pb b = { out, 0, cap };
    if (lo) pb_u64(&b, 1, lo);
    if (hi) pb_u64(&b, 2, hi);
    return b.len;
}
static size_t enc_client_req(uint8_t *out, size_t cap, uint64_t lo, uint64_t hi,
                             uint32_t msg_id, const uint8_t *std_req, size_t slen) {
    pb b = { out, 0, cap };
    uint8_t s[32]; size_t n = enc_suid(s, sizeof(s), lo, hi);
    pb_bytes(&b, 1, s, n);
    pb_u64(&b, 2, msg_id);
    if (std_req && slen) pb_bytes(&b, 4, std_req, slen);
    return b.len;
}
static void hexdump(const char *tag, const uint8_t *d, size_t n) {
    fprintf(stderr, "%s (%zu):", tag, n);
    for (size_t i = 0; i < n && i < 200; i++) fprintf(stderr, " %02x", d[i]);
    fprintf(stderr, "\n");
}

static void qmi_hdr(uint8_t *out, uint8_t type, uint16_t txn, uint16_t msgid,
                    uint16_t len) {
    out[0] = type;
    out[1] = txn & 0xff; out[2] = txn >> 8;
    out[3] = msgid & 0xff; out[4] = msgid >> 8;
    out[5] = len & 0xff; out[6] = len >> 8;
}

int main(int argc, char **argv) {
    int with_hdr = argc > 1 && !strcmp(argv[1], "hdr");
    int fd = socket(AF_QIPCRTR, SOCK_DGRAM, 0);
    if (fd < 0) { perror("socket"); return 1; }
    struct sockaddr_qrtr local = { AF_QIPCRTR, 0, 0 };
    socklen_t sl = sizeof(local);
    if (getsockname(fd, (struct sockaddr *)&local, &sl) < 0) { perror("getsockname"); return 1; }
    uint32_t nid = local.sq_node;
    if (bind(fd, (struct sockaddr *)&local, sizeof(local)) < 0) { perror("bind"); return 1; }
    sl = sizeof(local);
    getsockname(fd, (struct sockaddr *)&local, &sl);
    fprintf(stderr, "QRTR node=%u port=%u with_hdr=%d\n", nid, local.sq_port, with_hdr);

    /* Discover SNS service svc=400 */
    struct sockaddr_qrtr ctrl = { AF_QIPCRTR, 1, QRTR_PORT_CTRL };
    struct qrtr_ctrl_pkt lk = { QRTR_TYPE_NEW_LOOKUP, 400, 0, 0, 0 };
    sendto(fd, &lk, sizeof(lk), 0, (struct sockaddr *)&ctrl, sizeof(ctrl));
    uint32_t snode = 0, sport = 0;
    uint8_t buf[4096];
    for (int i = 0; i < 40 && !snode; i++) {
        struct sockaddr_qrtr from; socklen_t fl = sizeof(from);
        ssize_t n = recvfrom(fd, buf, sizeof(buf), 0, (struct sockaddr *)&from, &fl);
        if (n < (ssize_t)sizeof(struct qrtr_ctrl_pkt)) continue;
        struct qrtr_ctrl_pkt *p = (struct qrtr_ctrl_pkt *)buf;
        if (p->cmd == QRTR_TYPE_NEW_SERVER && p->service == 400) {
            snode = p->node; sport = p->port;
            fprintf(stderr, "SNS server node=%u port=%u inst=0x%x\n", snode, sport, p->instance);
        }
    }
    if (!snode) { fprintf(stderr, "SNS service not found\n"); return 2; }
    struct sockaddr_qrtr dst = { AF_QIPCRTR, snode, sport };

    /* SNS_SUID_REQ (msg_id=512) for accel, sent to SUID 0 */
    uint8_t suid_req[128], std_req[256], pdu[512], wire[512];
    pb sr = { suid_req, 0, sizeof(suid_req) };
    pb_str(&sr, 1, "accel");
    size_t slen = enc_std_req(std_req, sizeof(std_req), suid_req, sr.len);
    size_t plen = enc_client_req(pdu, sizeof(pdu), 0, 0, 512, std_req, slen);
    fprintf(stderr, "SUID_REQ pdu_len=%zu\n", plen);
    hexdump("  pdu", pdu, plen);
    /* QMI TLV 0x01: uint16 payload_len + protobuf request */
    uint8_t tlv[512];
    tlv[0] = 0x01;
    uint16_t tlv_len = (uint16_t)(plen + 2);
    tlv[1] = tlv_len & 0xff; tlv[2] = tlv_len >> 8;
    tlv[3] = plen & 0xff; tlv[4] = plen >> 8;
    memcpy(tlv + 5, pdu, plen);
    qmi_hdr(wire, with_hdr ? 0x00 : 0x01, 1, 0x20, (uint16_t)(tlv_len + 3));
    memcpy(wire + 7, tlv, tlv_len + 3);
    fprintf(stderr, "QMI req %zu bytes\n", tlv_len + 10);
    hexdump("  wire", wire, tlv_len + 10);
    sendto(fd, wire, tlv_len + 10, 0, (struct sockaddr *)&dst, sizeof(dst));

    for (int i = 0; i < 30; i++) {
        struct sockaddr_qrtr from; socklen_t fl = sizeof(from);
        ssize_t n = recvfrom(fd, buf, sizeof(buf), 0, (struct sockaddr *)&from, &fl);
        if (n > 0) {
            fprintf(stderr, "RX %zd from node=%u port=%u\n", n, from.sq_node, from.sq_port);
            hexdump("  ", buf, (size_t)n);
        }
    }
    close(fd);
    return 0;
}
