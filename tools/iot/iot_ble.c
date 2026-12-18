/* iot_ble.c - pure BLE protocol helpers (no HCI I/O).
 *
 * Advertising/EIR decoding, ATT PDU encode/decode and HCI ACL framing used
 * by the BLE central in iot_bt.c.  Kept separate so the host unit tests can
 * check every codec without a Bluetooth controller.
 */
#include <string.h>

#include "iot.h"

static uint16_t rd16(const uint8_t *p)
{
	return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static void wr16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v & 0xff);
	p[1] = (uint8_t)(v >> 8);
}

void iot_ble_parse_adv(const uint8_t *data, int len, struct iot_adv_info *out)
{
	memset(out, 0, sizeof(*out));
	if (!data || len <= 0)
		return;
	int i = 0;
	while (i < len) {
		int l = data[i];
		if (l == 0)
			break;
		if (i + 1 + l > len)
			break;
		uint8_t type = data[i + 1];
		const uint8_t *v = data + i + 2;
		int vlen = l - 1;
		if (type == 0x01 && vlen >= 1) {
			if (v[0] & 0x03)
				out->connectable = 1;
		} else if ((type == 0x09 || type == 0x08) && vlen > 0 &&
			   !out->has_name) {
			int n = vlen;
			if (n > (int)sizeof(out->name) - 1)
				n = (int)sizeof(out->name) - 1;
			memcpy(out->name, v, (size_t)n);
			out->name[n] = 0;
			out->has_name = 1;
		} else if ((type == 0x02 || type == 0x03) && vlen >= 2) {
			for (int k = 0; k + 1 < vlen; k += 2) {
				if (rd16(v + k) == IOT_BLE_SVC_NOVA)
					out->has_service_ffe0 = 1;
			}
		} else if (type == 0x0a && vlen >= 1) {
			out->tx_power = (int8_t)v[0];
		}
		i += l + 1;
	}
}

int iot_att_encode_mtu_req(uint8_t *buf, uint16_t mtu)
{
	buf[0] = IOT_ATT_OP_MTU_REQ;
	wr16(buf + 1, mtu);
	return 3;
}

int iot_att_encode_read_by_group(uint8_t *buf, uint16_t start, uint16_t end)
{
	buf[0] = IOT_ATT_OP_READ_BY_GROUP_REQ;
	wr16(buf + 1, start);
	wr16(buf + 3, end);
	wr16(buf + 5, 0x2800);   /* primary service */
	return 7;
}

int iot_att_encode_read_by_type(uint8_t *buf, uint16_t start, uint16_t end,
				uint16_t uuid)
{
	buf[0] = IOT_ATT_OP_READ_BY_TYPE_REQ;
	wr16(buf + 1, start);
	wr16(buf + 3, end);
	wr16(buf + 5, uuid);
	return 7;
}

int iot_att_encode_find_info(uint8_t *buf, uint16_t start, uint16_t end)
{
	buf[0] = IOT_ATT_OP_FIND_INFO_REQ;
	wr16(buf + 1, start);
	wr16(buf + 3, end);
	return 5;
}

int iot_att_encode_write_req(uint8_t *buf, uint16_t handle,
			     const uint8_t *val, int vlen)
{
	buf[0] = IOT_ATT_OP_WRITE_REQ;
	wr16(buf + 1, handle);
	if (vlen > 0)
		memcpy(buf + 3, val, (size_t)vlen);
	return 3 + vlen;
}

int iot_att_encode_write_cmd(uint8_t *buf, uint16_t handle,
			     const uint8_t *val, int vlen)
{
	buf[0] = IOT_ATT_OP_WRITE_CMD;
	wr16(buf + 1, handle);
	if (vlen > 0)
		memcpy(buf + 3, val, (size_t)vlen);
	return 3 + vlen;
}

int iot_att_encode_confirm(uint8_t *buf)
{
	buf[0] = IOT_ATT_OP_CONFIRM;
	return 1;
}

int iot_att_parse_groups(const uint8_t *pdu, int len, struct iot_att_group *out,
			 int max)
{
	if (!pdu || len < 2 || pdu[0] != IOT_ATT_OP_READ_BY_GROUP_RSP)
		return 0;
	int elen = pdu[1];
	if (elen != 6)          /* only 16-bit service UUIDs are handled */
		return 0;
	int n = 0;
	for (int off = 2; off + elen <= len && n < max; off += elen) {
		out[n].start = rd16(pdu + off);
		out[n].end = rd16(pdu + off + 2);
		out[n].uuid = rd16(pdu + off + 4);
		n++;
	}
	return n;
}

int iot_att_parse_chars(const uint8_t *pdu, int len, struct iot_att_char *out,
			int max)
{
	if (!pdu || len < 2 || pdu[0] != IOT_ATT_OP_READ_BY_TYPE_RSP)
		return 0;
	int elen = pdu[1];
	if (elen != 7 && elen != 21)
		return 0;
	int n = 0;
	for (int off = 2; off + elen <= len && n < max; off += elen) {
		out[n].decl_handle = rd16(pdu + off);
		out[n].props = pdu[off + 2];
		out[n].value_handle = rd16(pdu + off + 3);
		out[n].uuid = elen == 7 ? rd16(pdu + off + 5) : 0;
		n++;
	}
	return n;
}

int iot_att_parse_read_rsp(const uint8_t *pdu, int len, uint8_t *out, int cap)
{
	if (!pdu || len < 1 || pdu[0] != IOT_ATT_OP_READ_RSP)
		return -1;
	int n = len - 1;
	if (n > cap)
		n = cap;
	if (n > 0 && out)
		memcpy(out, pdu + 1, (size_t)n);
	return n;
}

int iot_att_parse_notify(const uint8_t *pdu, int len, uint16_t *handle,
			 const uint8_t **value, int *vlen)
{
	if (!pdu || len < 3)
		return 0;
	if (pdu[0] != IOT_ATT_OP_NOTIFY && pdu[0] != IOT_ATT_OP_INDICATE)
		return 0;
	if (handle)
		*handle = rd16(pdu + 1);
	if (value)
		*value = pdu + 3;
	if (vlen)
		*vlen = len - 3;
	return 1;
}

int iot_att_parse_error(const uint8_t *pdu, int len, uint16_t *req_op,
			uint16_t *handle, uint8_t *code)
{
	if (!pdu || len < 5 || pdu[0] != IOT_ATT_OP_ERROR_RSP)
		return 0;
	if (req_op)
		*req_op = pdu[1];
	if (handle)
		*handle = rd16(pdu + 2);
	if (code)
		*code = pdu[4];
	return 1;
}

int iot_hci_build_acl(uint8_t *pkt, int cap, uint16_t conn_handle,
		      const uint8_t *att, int attlen)
{
	int total = 9 + attlen;
	if (!pkt || attlen < 0 || cap < total)
		return -1;
	pkt[0] = 0x02;                           /* H4 ACL */
	uint16_t h = (uint16_t)((conn_handle & 0x0fff) | (0x2 << 12));
	wr16(pkt + 1, h);
	wr16(pkt + 3, (uint16_t)(4 + attlen));   /* ACL data length */
	wr16(pkt + 5, (uint16_t)attlen);         /* L2CAP length */
	wr16(pkt + 7, 4);                        /* L2CAP CID 4 = ATT */
	memcpy(pkt + 9, att, (size_t)attlen);
	return total;
}

int iot_hci_parse_acl(const uint8_t *pkt, int len, uint16_t *conn_handle,
		      const uint8_t **att, int *attlen)
{
	if (!pkt || len < 9 || pkt[0] != 0x02)
		return 0;
	uint16_t h = rd16(pkt + 1);
	if ((h >> 12) & 1)      /* continuation fragment: not assembled here */
		return 0;
	int dlen = rd16(pkt + 3);
	int l2len = rd16(pkt + 5);
	int cid = rd16(pkt + 7);
	if (cid != 4 || dlen < 4 || 5 + dlen > len)
		return 0;
	int alen = l2len;
	if (alen > dlen - 4)
		alen = dlen - 4;
	if (conn_handle)
		*conn_handle = h & 0x0fff;
	if (att)
		*att = pkt + 9;
	if (attlen)
		*attlen = alen;
	return 1;
}
