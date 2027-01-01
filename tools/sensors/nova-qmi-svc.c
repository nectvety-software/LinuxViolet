/* Bionic QMI CCI SUID probe using exact libssc calling conventions:
 * qmi_client_get_service_list(obj, infos, &count, &np)
 * qmi_client_init(&info, obj, ind_cb, user, &cp, &client)
 * qmi_client_send_msg_sync(client, 0x20, cbuf, 1008, resp, 32, &rlen)
 *
 * Run with LD_PRELOAD=/vendor/lib64/liblogtrace.so (pthread_condattr_setclock shim).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef void *qmi_idl_service_object_type;
typedef void *qmi_client_type;
typedef int qmi_client_error_type;
typedef struct { uint64_t opaque[96]; } nova_qmi_os_params;
typedef void (*qmi_client_ind_cb)(qmi_client_type, unsigned int,
                                  void *, int, void *);

extern qmi_idl_service_object_type SNS_CLIENT_SVC_get_service_object_internal_v01(
    int major, int minor, int revision);
extern qmi_client_error_type qmi_client_get_service_list(
    qmi_idl_service_object_type, void *infos, uint32_t *count,
    nova_qmi_os_params *);
extern qmi_client_error_type qmi_client_init(
    const void *service_info, qmi_idl_service_object_type,
    qmi_client_ind_cb, void *, nova_qmi_os_params *, qmi_client_type *);
extern qmi_client_error_type qmi_client_send_msg_sync(qmi_client_type,
                                                      unsigned int,
                                                      void *, int,
                                                      void *, int, int *);
extern qmi_client_error_type qmi_client_release(qmi_client_type);
extern void qmi_fw_cci_init(void);
extern int qmi_cci_debug_level;

typedef struct { uint8_t *p; size_t len, cap; } pb;
static void pv(pb *b, uint64_t v) {
    while (v >= 0x80) { b->p[b->len++] = (uint8_t)((v & 0x7f) | 0x80); v >>= 7; }
    b->p[b->len++] = (uint8_t)v;
}
static void pt(pb *b, unsigned f, unsigned w) { pv(b, ((uint64_t)f << 3) | w); }
static void p64(pb *b, unsigned f, uint64_t v) {
    pt(b, f, 1);
    if (b->len + 8 <= b->cap) { memcpy(b->p + b->len, &v, 8); b->len += 8; }
}
static void p32(pb *b, unsigned f, uint32_t v) {
    pt(b, f, 5);
    if (b->len + 4 <= b->cap) { memcpy(b->p + b->len, &v, 4); b->len += 4; }
}
static void pvar(pb *b, unsigned f, uint64_t v) { pt(b, f, 0); pv(b, v); }
static void pbytes(pb *b, unsigned f, const void *d, size_t n) {
    pt(b, f, 2); pv(b, n);
    if (b->len + n <= b->cap) { memcpy(b->p + b->len, d, n); b->len += n; }
}
static void hexdump(const char *tag, const uint8_t *d, size_t n) {
    fprintf(stderr, "%s (%zu):", tag, n);
    for (size_t i = 0; i < n && i < 240; i++) fprintf(stderr, " %02x", d[i]);
    fprintf(stderr, "\n");
}
static void ind_cb(qmi_client_type h, unsigned int id, void *buf, int len, void *data) {
    (void)h; (void)data;
    fprintf(stderr, "IND id=0x%x len=%d\n", id, len);
    hexdump("  ind", buf, (size_t)len);
}

int main(int argc, char **argv) {
    const char *type = argc > 1 ? argv[1] : "accel";
    int flags = argc > 2 ? argv[2][0] - '0' : 0;
    qmi_idl_service_object_type obj =
        SNS_CLIENT_SVC_get_service_object_internal_v01(1, 2, 6);
    fprintf(stderr, "obj=%p\n", obj);
    if (!obj) return 1;
    qmi_cci_debug_level = 3;
    qmi_fw_cci_init();

    uint8_t infos[64 * 64];
    memset(infos, 0, sizeof(infos));
    uint32_t count = 64;
    nova_qmi_os_params np; memset(&np, 0, sizeof(np));
    np.opaque[1] = 0;  /* CLOCK_MONOTONIC in timedwait */
    fprintf(stderr, "calling qmi_client_get_service_list\n");
    int rc = qmi_client_get_service_list(obj, infos, &count, &np);
    fprintf(stderr, "get_service_list rc=%d count=%u\n", rc, count);
    for (uint32_t i = 0; i < count && i < 8; i++)
        hexdump("  info", infos + i * 20, 20);
    if (rc != 0 || count == 0) return 2;

    nova_qmi_os_params cp; memset(&cp, 0, sizeof(cp));
    cp.opaque[1] = 0;
    qmi_client_type client = NULL;
    rc = qmi_client_init(infos, obj, ind_cb, NULL, &cp, &client);
    fprintf(stderr, "qmi_client_init rc=%d handle=%p\n", rc, client);
    if (rc != 0 || !client) return 3;

    uint8_t inner[128], pdu[256], cbuf[1024], resp[64];
    pb ib = { inner, 0, sizeof(inner) };
    pbytes(&ib, 1, type, strlen(type));
    if (flags & 1) pvar(&ib, 2, 1); /* register_updates */
    if (flags & 2) pvar(&ib, 3, 1); /* default_only */
    pb rb = { pdu, 0, sizeof(pdu) };
    uint8_t suid[24]; pb sb = { suid, 0, sizeof(suid) };
    p64(&sb, 1, 0xABABABABABABABABULL);
    p64(&sb, 2, 0xABABABABABABABABULL);
    pbytes(&rb, 1, suid, sb.len);
    p32(&rb, 2, 512);
    uint8_t susp[8]; pb sp = { susp, 0, sizeof(susp) };
    pvar(&sp, 1, 1);
    pbytes(&rb, 3, susp, sp.len);
    uint8_t req[160]; pb rq = { req, 0, sizeof(req) };
    pbytes(&rq, 2, inner, ib.len);
    pbytes(&rb, 4, req, rq.len);

    memset(cbuf, 0, sizeof(cbuf));
    uint32_t plen = (uint32_t)rb.len;
    memcpy(cbuf, &plen, 4);
    memcpy(cbuf + 4, pdu, plen);
    uint16_t tail = 0x0101;
    memcpy(cbuf + 1004, &tail, 2);
    hexdump("protobuf", pdu, rb.len);

    int rlen = 0;
    rc = qmi_client_send_msg_sync(client, 0x20, cbuf, 1008, resp, sizeof(resp), &rlen);
    fprintf(stderr, "send_msg_sync rc=%d rlen=%d\n", rc, rlen);
    hexdump("  resp", resp, (size_t)rlen);
    sleep(5);
    qmi_client_release(client);
    return 0;
}
