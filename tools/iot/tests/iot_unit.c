/* Host unit tests for the pure nova-iot modules (iot_core.c + iot_ble.c).
 *
 * Build & run on the host:
 *   gcc -O1 -I tools/iot -o out/iot-unit tests/iot_unit.c \
 *       tools/iot/iot_core.c tools/iot/iot_ble.c
 *   ./out/iot-unit
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "iot.h"

static int checks, fails;

#define CHECK(cond) do { \
	checks++; \
	if (!(cond)) { \
		fails++; \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
	} \
} while (0)

static void test_models(void)
{
	CHECK(iot_model_from_name("ESP32") == IOT_M_ESP32);
	CHECK(iot_model_from_name("ESP32-S3") == IOT_M_ESP32S3);
	CHECK(iot_model_from_name("ESP32-S3-DevKitC") == IOT_M_ESP32S3);
	CHECK(iot_model_from_name("ESP32C6") == IOT_M_ESP32C6);
	CHECK(iot_model_from_name("esp32-c6") == IOT_M_ESP32C6);
	CHECK(iot_model_from_name("nhiệt độ") == IOT_M_UNKNOWN);

	const struct iot_model_info *s3 = iot_model_info(IOT_M_ESP32S3);
	CHECK(strcmp(s3->name, "ESP32-S3") == 0);
	CHECK(s3->wifi == 1 && s3->bt_classic == 0 && s3->ble == 1 &&
	      s3->usb_cdc == 1);
	const struct iot_model_info *e32 = iot_model_info(IOT_M_ESP32);
	CHECK(e32->bt_classic == 1 && e32->usb_cdc == 0);
	const struct iot_model_info *c6 = iot_model_info(IOT_M_ESP32C6);
	CHECK(c6->bt_classic == 0 && c6->usb_cdc == 1 && c6->ble == 1);
	CHECK(strcmp(iot_transport_short(IOT_BLE), "BLE") == 0);
	CHECK(strcmp(iot_transport_short(IOT_USB), "USB-C") == 0);
}

static void test_discovery(void)
{
	char buf[64];
	int n = iot_format_discover(buf, sizeof(buf));
	CHECK(n == 20);
	CHECK(strcmp(buf, "NOVA-IOT/1 DISCOVER\n") == 0);
	CHECK(iot_format_discover(buf, 8) == -1);

	struct iot_device d;
	const char *hello = "NOVA-IOT/1 HELLO model=ESP32-S3 name=PhòngKhách "
			    "mac=AA:BB:CC:DD:EE:FF fw=1.2.0 port=4300\n";
	CHECK(iot_parse_hello(hello, (int)strlen(hello), &d) == 1);
	CHECK(strcmp(d.name, "PhòngKhách") == 0);
	CHECK(strcmp(d.address, "") == 0);
	CHECK(d.model == IOT_M_ESP32S3);
	CHECK(d.port == 4300);
	CHECK(strcmp(d.detail, "fw 1.2.0") == 0);

	const char *minimal = "NOVA-IOT/1 HELLO model=ESP32-C6 mac=11:22:33:44:55:66\n";
	CHECK(iot_parse_hello(minimal, (int)strlen(minimal), &d) == 1);
	CHECK(d.model == IOT_M_ESP32C6);
	CHECK(d.port == IOT_DEFAULT_TCP_PORT);
	CHECK(strstr(d.name, "11:22:33:44:55:66") != NULL);
	CHECK(d.detail[0] == 0);

	const char *discover = "NOVA-IOT/1 DISCOVER\n";
	CHECK(iot_parse_hello(discover, (int)strlen(discover), &d) == 0);
	const char *garbage = "HELLO model=ESP32\n";
	CHECK(iot_parse_hello(garbage, (int)strlen(garbage), &d) == 0);
	const char *ip = "NOVA-IOT/1 HELLO ip=192.168.4.1 model=ESP32 port=99999\n";
	CHECK(iot_parse_hello(ip, (int)strlen(ip), &d) == 1);
	CHECK(strcmp(d.address, "192.168.4.1") == 0);
	CHECK(d.port == IOT_DEFAULT_TCP_PORT);   /* out of range -> default */
}

static void test_persistence(void)
{
	const char *path = "out/iot-unit-devices.txt";
	remove(path);
	struct iot_device in[3];
	memset(in, 0, sizeof(in));

	in[0].transport = IOT_WIFI;
	snprintf(in[0].name, sizeof(in[0].name), "Bo điều khiển|vườn");
	snprintf(in[0].address, sizeof(in[0].address), "192.168.4.1");
	in[0].port = 4210;
	in[0].model = IOT_M_ESP32;
	in[0].saved = 1;
	snprintf(in[0].detail, sizeof(in[0].detail), "fw 1.0");

	in[1].transport = IOT_USB;
	snprintf(in[1].name, sizeof(in[1].name), "ESP32-S3 USB");
	snprintf(in[1].address, sizeof(in[1].address), "/dev/ttyACM0");
	in[1].port = IOT_DEFAULT_BAUD;
	in[1].model = IOT_M_ESP32S3;
	in[1].saved = 1;

	in[2].transport = IOT_BLE;
	snprintf(in[2].name, sizeof(in[2].name), "Không lưu");
	snprintf(in[2].address, sizeof(in[2].address), "AA:BB:CC:DD:EE:FF");
	in[2].model = IOT_M_UNKNOWN;
	in[2].saved = 0;   /* must not be written */

	CHECK(iot_devices_save(path, in, 3) == 2);

	struct iot_device out[8];
	int n = iot_devices_load(path, out, 8);
	CHECK(n == 2);
	CHECK(out[0].transport == IOT_WIFI);
	CHECK(strcmp(out[0].address, "192.168.4.1") == 0);
	CHECK(out[0].port == 4210);
	CHECK(out[0].model == IOT_M_ESP32);
	CHECK(out[0].saved == 1);
	CHECK(strcmp(out[0].name, "Bo điều khiển vườn") == 0); /* '|' sanitized */
	CHECK(strcmp(out[0].detail, "fw 1.0") == 0);
	CHECK(out[1].transport == IOT_USB);
	CHECK(strcmp(out[1].address, "/dev/ttyACM0") == 0);
	CHECK(out[1].port == IOT_DEFAULT_BAUD);

	/* malformed lines are skipped */
	FILE *f = fopen(path, "a");
	fprintf(f, "badline\nwifi|x|y|notaport|99|\n");
	fclose(f);
	n = iot_devices_load(path, out, 8);
	CHECK(n == 3);
	CHECK(strcmp(out[2].address, "y") == 0);
	CHECK(out[2].port == IOT_DEFAULT_TCP_PORT);
	CHECK(out[2].model == IOT_M_UNKNOWN);

	CHECK(iot_devices_load("out/iot-unit-missing.txt", out, 8) == 0);
	remove(path);

	const char *sp = "out/iot-unit-settings.txt";
	remove(sp);
	int eol = -1;
	CHECK(iot_settings_load(sp, &eol) == -1);
	CHECK(iot_settings_save(sp, IOT_EOL_CRLF) == 0);
	CHECK(iot_settings_load(sp, &eol) == IOT_EOL_CRLF && eol == IOT_EOL_CRLF);
	f = fopen(sp, "w");
	fprintf(f, "eol=7\n");
	fclose(f);
	CHECK(iot_settings_load(sp, &eol) == -1 && eol == IOT_EOL_CRLF);
	remove(sp);
}

static void test_framing(void)
{
	struct iot_link l;
	memset(&l, 0, sizeof(l));
	l.fd = -1;

	iot_link_mark_online(&l, 1000);
	CHECK(l.state == IOT_LINK_ONLINE);
	CHECK(l.connected_ms == 1000);

	/* LF, CRLF and split chunks must each yield clean lines */
	const char *a = "OK 1\r\nnh";
	const char *b = "iệt độ 27.5\n\nREADY\n";
	iot_link_rx_bytes(&l, a, (int)strlen(a));
	CHECK(l.log_count == 2);   /* online info + "OK 1" */
	iot_link_rx_bytes(&l, b, (int)strlen(b));
	CHECK(l.log_count == 4);   /* blank line skipped */
	int dir = 0;
	char line[IOT_LOG_TEXT];
	CHECK(iot_log_at(&l, 0, &dir, line, sizeof(line)) == 0);
	CHECK(dir == IOT_LOG_RX && strcmp(line, "READY") == 0);
	CHECK(iot_log_at(&l, 1, &dir, line, sizeof(line)) == 0);
	CHECK(strcmp(line, "nhiệt độ 27.5") == 0);
	CHECK(iot_log_at(&l, 2, &dir, line, sizeof(line)) == 0);
	CHECK(dir == IOT_LOG_RX && strcmp(line, "OK 1") == 0);
	CHECK(iot_log_at(&l, 3, &dir, line, sizeof(line)) == 0);
	CHECK(dir == IOT_LOG_INFO);   /* "Đã kết nối ..." */
	CHECK(iot_log_at(&l, 4, NULL, NULL, 0) == -1);
	CHECK(l.rx_bytes == (long)(strlen(a) + strlen(b)));

	/* ring overflow keeps the newest IOT_LOG_LINES entries */
	for (int i = 0; i < IOT_LOG_LINES + 20; i++) {
		char t[32];
		snprintf(t, sizeof(t), "r%d\n", i);
		iot_link_rx_bytes(&l, t, (int)strlen(t));
	}
	CHECK(l.log_count == 4 + IOT_LOG_LINES + 20);
	CHECK(iot_log_at(&l, 0, &dir, line, sizeof(line)) == 0);
	CHECK(strcmp(line, "r83") == 0);
	CHECK(iot_log_at(&l, IOT_LOG_LINES - 1, &dir, line, sizeof(line)) == 0);
	CHECK(strcmp(line, "r20") == 0);
	CHECK(iot_log_at(&l, IOT_LOG_LINES, NULL, NULL, 0) == -1);

	iot_link_mark_error(&l, "Mất kết nối");
	CHECK(l.state == IOT_LINK_ERROR);
	CHECK(strcmp(l.status, "Mất kết nối") == 0);

	/* TX line endings */
	char out[32];
	CHECK(iot_format_tx_line(IOT_EOL_LF, "PING", out, sizeof(out)) == 5);
	CHECK(strcmp(out, "PING\n") == 0);
	CHECK(iot_format_tx_line(IOT_EOL_CRLF, "PING", out, sizeof(out)) == 6);
	CHECK(strcmp(out, "PING\r\n") == 0);
	CHECK(iot_format_tx_line(IOT_EOL_CR, "PING", out, sizeof(out)) == 5);
	CHECK(strcmp(out, "PING\r") == 0);
	CHECK(iot_format_tx_line(99, "PING", out, sizeof(out)) == 5);
	CHECK(iot_format_tx_line(IOT_EOL_LF, "0123456789012345678901234567890",
				 out, 8) == -1);

	/* log truncation keeps UTF-8 valid (no split sequence) */
	memset(&l, 0, sizeof(l));
	char longline[700];
	int k = 0;
	while (k < (int)sizeof(longline) - 4) {
		memcpy(longline + k, "ệ", 3);
		k += 3;
	}
	longline[k] = 0;
	iot_log_push(&l, IOT_LOG_RX, longline);
	CHECK(l.log_count == 1);
	iot_log_at(&l, 0, NULL, line, sizeof(line));
	int ll = (int)strlen(line);
	CHECK(ll == 156);   /* 52 whole characters, cut at a boundary */
	CHECK((unsigned char)line[ll - 1] == 0x87);   /* last byte of "ệ" */
}

static void test_adv(void)
{
	/* flags(3) + complete name "ESP32-S3" + 16-bit UUID 0xFFE0 */
	uint8_t adv[] = {
		0x02, 0x01, 0x06,
		0x09, 0x09, 'E', 'S', 'P', '3', '2', '-', 'S', '3',
		0x03, 0x03, 0xe0, 0xff,
		0x02, 0x0a, 0xf4
	};
	struct iot_adv_info ai;
	iot_ble_parse_adv(adv, (int)sizeof(adv), &ai);
	CHECK(ai.has_name == 1);
	CHECK(strcmp(ai.name, "ESP32-S3") == 0);
	CHECK(ai.connectable == 1);
	CHECK(ai.has_service_ffe0 == 1);
	CHECK(ai.tx_power == -12);

	/* truncated AD structure must not read past the end */
	uint8_t bad[] = { 0x09, 0x09, 'A', 'B' };
	iot_ble_parse_adv(bad, (int)sizeof(bad), &ai);
	CHECK(ai.has_name == 0);
	iot_ble_parse_adv(adv, 0, &ai);
	CHECK(ai.has_name == 0 && ai.connectable == 0);

	/* shortened name only */
	uint8_t shortn[] = { 0x04, 0x08, 'C', '6', '!' };
	iot_ble_parse_adv(shortn, (int)sizeof(shortn), &ai);
	CHECK(ai.has_name && strcmp(ai.name, "C6!") == 0);
}

static void test_att(void)
{
	uint8_t b[64];
	CHECK(iot_att_encode_mtu_req(b, 247) == 3);
	CHECK(b[0] == 0x02 && b[1] == 247 && b[2] == 0);

	CHECK(iot_att_encode_read_by_group(b, 0x0001, 0xffff) == 7);
	CHECK(b[0] == 0x10 && b[1] == 0x01 && b[2] == 0x00 &&
	      b[3] == 0xff && b[4] == 0xff && b[5] == 0x00 && b[6] == 0x28);

	CHECK(iot_att_encode_read_by_type(b, 0x0020, 0x0030, 0x2803) == 7);
	CHECK(b[0] == 0x08 && b[1] == 0x20 && b[2] == 0x00 &&
	      b[3] == 0x30 && b[4] == 0x00 && b[5] == 0x03 && b[6] == 0x28);

	CHECK(iot_att_encode_find_info(b, 0x0015, 0x0018) == 5);
	CHECK(b[0] == 0x04 && b[1] == 0x15 && b[3] == 0x18);

	const uint8_t val[2] = { 0x01, 0x00 };
	CHECK(iot_att_encode_write_req(b, 0x0016, val, 2) == 5);
	CHECK(b[0] == 0x12 && b[1] == 0x16 && b[2] == 0x00 && b[3] == 1 &&
	      b[4] == 0);
	CHECK(iot_att_encode_write_cmd(b, 0x0012, val, 2) == 5);
	CHECK(b[0] == 0x52 && b[1] == 0x12 && b[3] == 1);
	CHECK(iot_att_encode_confirm(b) == 1 && b[0] == 0x1e);

	/* READ_BY_GROUP_RSP: generic access + vendor FFE0 */
	uint8_t grp[] = {
		0x11, 0x06,
		0x01, 0x00, 0x05, 0x00, 0x00, 0x18,
		0x06, 0x00, 0x0f, 0x00, 0xe0, 0xff
	};
	struct iot_att_group g[4];
	int ng = iot_att_parse_groups(grp, (int)sizeof(grp), g, 4);
	CHECK(ng == 2);
	CHECK(g[0].start == 0x0001 && g[0].end == 0x0005 && g[0].uuid == 0x1800);
	CHECK(g[1].start == 0x0006 && g[1].end == 0x000f && g[1].uuid == 0xffe0);
	grp[1] = 20;   /* 128-bit entries are ignored */
	CHECK(iot_att_parse_groups(grp, (int)sizeof(grp), g, 4) == 0);

	/* READ_BY_TYPE_RSP: RX FFE1 (write no rsp) + TX FFE2 (notify) */
	uint8_t chr[] = {
		0x09, 0x07,
		0x10, 0x00, 0x04, 0x11, 0x00, 0xe1, 0xff,
		0x13, 0x00, 0x10, 0x14, 0x00, 0xe2, 0xff
	};
	struct iot_att_char c[4];
	int nc = iot_att_parse_chars(chr, (int)sizeof(chr), c, 4);
	CHECK(nc == 2);
	CHECK(c[0].decl_handle == 0x0010 && c[0].props == 0x04 &&
	      c[0].value_handle == 0x0011 && c[0].uuid == 0xffe1);
	CHECK(c[1].props == 0x10 && c[1].value_handle == 0x0014 &&
	      c[1].uuid == 0xffe2);

	/* 128-bit characteristic entry (21 bytes) yields uuid 0 */
	uint8_t chr128[23];
	chr128[0] = 0x09;
	chr128[1] = 21;
	memset(chr128 + 2, 0, 21);
	chr128[2 + 2] = 0x08;     /* write */
	chr128[2 + 3] = 0x22;     /* value handle */
	nc = iot_att_parse_chars(chr128, 23, c, 4);
	CHECK(nc == 1 && c[0].uuid == 0 && c[0].value_handle == 0x0022);

	/* notification + indication */
	uint8_t ntf[] = { 0x1b, 0x14, 0x00, 'O', 'K', '\n' };
	uint16_t h = 0;
	const uint8_t *v = NULL;
	int vl = 0;
	CHECK(iot_att_parse_notify(ntf, (int)sizeof(ntf), &h, &v, &vl) == 1);
	CHECK(h == 0x0014 && vl == 3 && !memcmp(v, "OK\n", 3));
	ntf[0] = 0x1d;
	CHECK(iot_att_parse_notify(ntf, (int)sizeof(ntf), &h, &v, &vl) == 1);
	ntf[0] = 0x09;
	CHECK(iot_att_parse_notify(ntf, (int)sizeof(ntf), &h, &v, &vl) == 0);

	/* error response */
	uint8_t err[] = { 0x01, 0x08, 0x30, 0x00, 0x0a };
	uint16_t rop = 0, eh = 0;
	uint8_t code = 0;
	CHECK(iot_att_parse_error(err, (int)sizeof(err), &rop, &eh, &code) == 1);
	CHECK(rop == 0x08 && eh == 0x0030 && code == 0x0a);
	CHECK(iot_att_parse_error(err, 3, &rop, &eh, &code) == 0);

	/* read response */
	uint8_t rr[] = { 0x0b, 1, 2, 3 };
	uint8_t out[8];
	CHECK(iot_att_parse_read_rsp(rr, 4, out, 8) == 3 && out[2] == 3);
	CHECK(iot_att_parse_read_rsp(b, 0, out, 8) == -1);
}

static void test_acl(void)
{
	const uint8_t att[] = { 0x52, 0x11, 0x00, 'P', 'I', 'N', 'G', '\n' };
	uint8_t pkt[64];
	int n = iot_hci_build_acl(pkt, sizeof(pkt), 0x0040, att,
				  (int)sizeof(att));
	CHECK(n == 9 + (int)sizeof(att));
	CHECK(pkt[0] == 0x02);
	CHECK(((pkt[1] | (pkt[2] << 8)) & 0x0fff) == 0x0040);
	CHECK(pkt[1] == 0x40 && pkt[2] == 0x20);   /* PB=10b start fragment */
	CHECK(pkt[3] == (uint8_t)(4 + sizeof(att)) && pkt[4] == 0);
	CHECK(pkt[5] == (uint8_t)sizeof(att) && pkt[6] == 0);
	CHECK(pkt[7] == 0x04 && pkt[8] == 0x00);   /* CID 4 = ATT */
	CHECK(!memcmp(pkt + 9, att, sizeof(att)));
	CHECK(iot_hci_build_acl(pkt, 4, 0x0040, att, 8) == -1);

	uint16_t h = 0;
	const uint8_t *a = NULL;
	int al = 0;
	CHECK(iot_hci_parse_acl(pkt, n, &h, &a, &al) == 1);
	CHECK(h == 0x0040 && al == (int)sizeof(att) && a == pkt + 9);
	CHECK(iot_hci_parse_acl(pkt, 5, &h, &a, &al) == 0);
	pkt[7] = 0x06;   /* SMP channel, not ATT */
	CHECK(iot_hci_parse_acl(pkt, n, &h, &a, &al) == 0);
	pkt[7] = 0x04;
	pkt[2] |= 0x10;  /* continuation fragment */
	CHECK(iot_hci_parse_acl(pkt, n, &h, &a, &al) == 0);
}

int main(void)
{
	test_models();
	test_discovery();
	test_persistence();
	test_framing();
	test_adv();
	test_att();
	test_acl();
	printf("iot_unit: %d checks, %d failures\n", checks, fails);
	return fails ? 1 : 0;
}
