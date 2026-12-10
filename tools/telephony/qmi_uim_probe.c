/* qmi_uim_probe - read SIM card status from the modem's UIM service over
 * Qualcomm IPC Router (AF_QIPCRTR), no libqmi.
 *
 *   qmi_uim_probe
 *
 * 1. QRTR NEW_LOOKUP for the QMI CTL service (svc 0) on the control port.
 * 2. CTL Get Client Id (0x0022) for the UIM service (0x0b).
 * 3. UIM Get Card Status (0x002f) with that client.
 *
 * Wire format on QRTR: no QMUX - 7-byte QMI header
 * (flags, transaction, message, tlv_length; little endian) + TLVs.
 */
#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef AF_QIPCRTR
#define AF_QIPCRTR 42
#endif

struct sockaddr_qrtr {
	unsigned short sq_family;
	unsigned int sq_node;
	unsigned int sq_port;
};

struct qrtr_ctrl_pkt {
	uint32_t cmd;
	uint32_t service, instance, node, port;
} __attribute__((packed));

#define QRTR_PORT_CTRL 0xfffffffeu
#define QRTR_NEW_LOOKUP 10
#define QRTR_NEW_SERVER 4

#define UIM_SERVICE 0x0b
#define UIM_GET_CARD_STATUS 0x002f
#define CTL_GET_CLIENT_ID   0x0022

static void put16(uint8_t *p, uint16_t v) { p[0] = v & 0xff; p[1] = v >> 8; }
static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

/* find a service through the QRTR control port; returns its port or -1 */
static int qrtr_lookup(int fd, unsigned node, unsigned service, unsigned instance)
{
	struct qrtr_ctrl_pkt p;
	memset(&p, 0, sizeof(p));
	p.cmd = QRTR_NEW_LOOKUP;
	p.service = service;
	p.instance = instance;
	struct sockaddr_qrtr dst = { AF_QIPCRTR, node, QRTR_PORT_CTRL };
	if (sendto(fd, &p, sizeof(p), 0, (struct sockaddr *)&dst, sizeof(dst)) < 0) {
		printf("lookup sendto: %s\n", strerror(errno));
		return -1;
	}
	struct sockaddr_qrtr from;
	socklen_t fl = sizeof(from);
	struct pollfd pfd = { fd, POLLIN, 0 };
	if (poll(&pfd, 1, 1000) <= 0) {
		printf("lookup svc %u: no reply\n", service);
		return -1;
	}
	int n = (int)recvfrom(fd, &p, sizeof(p), 0, (struct sockaddr *)&from, &fl);
	if (n < (int)sizeof(p) || p.cmd != QRTR_NEW_SERVER) {
		printf("lookup svc %u: no NEW_SERVER (n=%d cmd=%u)\n", service, n,
		       n > 0 ? p.cmd : 0);
		return -1;
	}
	printf("lookup svc %u inst %u -> node %u port %u\n", p.service, p.instance,
	       p.node, p.port);
	return (int)p.port;
}

/* send a bare QMI request (no QMUX) to a QRTR port */
static int qmi_send(int fd, unsigned node, int port, uint16_t txn, uint16_t msg_id,
		    const uint8_t *tlv, int tlvlen)
{
	uint8_t buf[128];
	int o = 0;
	buf[o++] = 0x00;                       /* flags: request */
	put16(buf + o, txn); o += 2;
	put16(buf + o, msg_id); o += 2;
	put16(buf + o, (uint16_t)tlvlen); o += 2;
	if (tlvlen) {
		memcpy(buf + o, tlv, tlvlen);
		o += tlvlen;
	}
	struct sockaddr_qrtr dst = { AF_QIPCRTR, node, (unsigned)port };
	int r = (int)sendto(fd, buf, o, 0, (struct sockaddr *)&dst, sizeof(dst));
	if (r < 0)
		printf("sendto port %d: %s\n", port, strerror(errno));
	return r;
}

static int qmi_recv(int fd, uint8_t *out, int max)
{
	struct pollfd p = { fd, POLLIN, 0 };
	if (poll(&p, 1, 1500) <= 0)
		return -1;
	uint8_t buf[512];
	struct sockaddr_qrtr from;
	socklen_t fl = sizeof(from);
	int n = (int)recvfrom(fd, buf, sizeof(buf), 0, (struct sockaddr *)&from, &fl);
	if (n < 7)
		return -1;
	if (n > max)
		n = max;
	memcpy(out, buf, n);
	return n;
}

static const uint8_t *qmi_tlv(const uint8_t *m, int len, uint8_t type, int *tlvlen)
{
	int i = 7;
	while (i + 3 <= len) {
		int l = get16(m + i + 1);
		if (i + 3 + l > len)
			break;
		if (m[i] == type) {
			*tlvlen = l;
			return m + i + 3;
		}
		i += 3 + l;
	}
	return NULL;
}

int main(void)
{
	int fd = socket(AF_QIPCRTR, SOCK_DGRAM, 0);
	if (fd < 0) {
		perror("socket(AF_QIPCRTR)");
		return 1;
	}
	struct sockaddr_qrtr self;
	socklen_t sl = sizeof(self);
	memset(&self, 0, sizeof(self));
	if (getsockname(fd, (struct sockaddr *)&self, &sl) < 0) {
		perror("getsockname");
		return 1;
	}
	printf("local node %u port %u\n", self.sq_node, self.sq_port);

	int ctl = -1;
	int client = -1;
	uint8_t tlv[3] = { 0x01, 0x01, UIM_SERVICE };
	uint8_t resp[256];
	/* QRTR carries bare QMI: try the CTL port directly */
	for (int pi = 0; pi < 2 && ctl < 0; pi++) {
		int port = pi == 0 ? 1 : 53;
		if (qmi_send(fd, 0, port, 1, CTL_GET_CLIENT_ID, tlv, sizeof(tlv)) <= 0)
			continue;
		int n = qmi_recv(fd, resp, sizeof(resp));
		if (n <= 0) {
			printf("ctl port %d: no reply\n", port);
			continue;
		}
		printf("ctl port %d reply %d bytes:", port, n);
		for (int i = 0; i < n && i < 32; i++)
			printf(" %02x", resp[i]);
		printf("\n");
		int l = 0;
		const uint8_t *v = qmi_tlv(resp, n, 0x01, &l);
		if (v && l >= 1) {
			client = l >= 2 ? v[1] : v[0];
			printf("client id for svc 0x%02x = %d\n", v[0], client);
			ctl = port;
		} else if ((v = qmi_tlv(resp, n, 0x02, &l)) && l >= 4) {
			printf("ctl error: result=%u error=%u\n", get16(v), get16(v + 2));
		}
	}
	(void)ctl;
	if (client < 0) {
		printf("cannot allocate UIM client\n");
		close(fd);
		return 1;
	}

	/* UIM Get Card Status */
	int uim = qrtr_lookup(fd, self.sq_node, UIM_SERVICE, 1);
	if (uim < 0) {
		printf("UIM service not found\n");
		close(fd);
		return 1;
	}
	if (qmi_send(fd, 0, uim, 2, UIM_GET_CARD_STATUS, NULL, 0) > 0) {
		int n = qmi_recv(fd, resp, sizeof(resp));
		if (n > 0) {
			printf("uim reply %d bytes:", n);
			for (int i = 0; i < n; i++)
				printf(" %02x", resp[i]);
			printf("\n");
			int l = 0;
			const uint8_t *v = qmi_tlv(resp, n, 0x02, &l);
			if (v && l >= 4)
				printf("uim result=%u error=%u\n", get16(v), get16(v + 2));
			v = qmi_tlv(resp, n, 0x10, &l);
			if (v && l >= 7) {
				int cards = v[6];
				printf("card %d state=%s, %d app(s)\n", v[0],
				       v[1] == 1 ? "present" : "absent", cards);
				int o = 7;
				for (int a = 0; a < cards && o + 3 <= l; a++) {
					printf("  app %d: type=%d state=%d%s\n", a, v[o], v[o + 1],
					       v[o + 1] == 4 ? " (ready)" : "");
					o += 3;
				}
			}
		} else {
			printf("uim: no reply\n");
		}
	}
	close(fd);
	return 0;
}
