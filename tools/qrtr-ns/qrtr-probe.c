/*
 * qrtr-probe - list QRTR services on the local fabric.
 *
 * The sensor service on SLPI only answers QMI once its QRTR port is known, and
 * msm-4.14 for violet ships no in-kernel name server, so a user-space `qrtr-ns`
 * answers lookups on the control port.  This tool asks for every service id the
 * sensor stack could use and prints the ones that answered:
 *
 *   qrtr-probe [first_service] [last_service] [wait_ms]
 *
 * A trailing "--listen <seconds>" mode instead dumps every announcement the
 * name service relays, which also catches services that only appear later.
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#ifndef AF_QIPCRTR
#define AF_QIPCRTR 42
#endif
#define QRTR_PORT_CTRL 0xfffffffeu
#define QRTR_NODE_BCAST 0xffffffffu

#define QRTR_LOCAL_NODE 1
#define QRTR_TYPE_HELLO 2
#define QRTR_TYPE_NEW_SERVER 4
#define QRTR_TYPE_DEL_SERVER 5
#define QRTR_TYPE_NEW_LOOKUP 10
#define QRTR_TYPE_DEL_LOOKUP 11
#define QRTR_TYPE_DEL_CLIENT 12
#define QRTR_TYPE_RESUME_TX 13
#define QRTR_TYPE_DEL_PROC 14

struct sockaddr_qrtr {
	unsigned short sq_family;
	uint32_t sq_node;
	uint32_t sq_port;
};

struct qrtr_ctrl_pkt {
	uint32_t cmd;
	union {
		struct {
			uint32_t service;
			uint32_t instance;
			uint32_t node;
			uint32_t port;
		} server;
		struct {
			uint32_t node;
			uint32_t port;
		} client;
	};
};

static const char *type_name(uint32_t type)
{
	switch (type) {
	case QRTR_TYPE_HELLO:
		return "hello";
	case QRTR_TYPE_NEW_SERVER:
		return "new-server";
	case QRTR_TYPE_DEL_SERVER:
		return "del-server";
	case QRTR_TYPE_NEW_LOOKUP:
		return "new-lookup";
	case QRTR_TYPE_DEL_LOOKUP:
		return "del-lookup";
	case QRTR_TYPE_DEL_CLIENT:
		return "del-client";
	case QRTR_TYPE_DEL_PROC:
		return "del-proc";
	default:
		return "other";
	}
}

static int send_ctrl(int sock, uint32_t type, uint32_t service, uint32_t instance,
		     uint32_t node, uint32_t port)
{
	struct sockaddr_qrtr dst;
	struct qrtr_ctrl_pkt pkt;

	memset(&pkt, 0, sizeof(pkt));
	pkt.cmd = type;
	pkt.server.service = service;
	pkt.server.instance = instance;
	pkt.server.node = node;
	pkt.server.port = port;
	memset(&dst, 0, sizeof(dst));
	dst.sq_family = AF_QIPCRTR;
	dst.sq_node = QRTR_NODE_BCAST;
	dst.sq_port = QRTR_PORT_CTRL;
	return sendto(sock, &pkt, sizeof(pkt), 0, (struct sockaddr *)&dst,
		      sizeof(dst));
}

static int open_socket(uint32_t port)
{
	struct sockaddr_qrtr local;
	struct timeval tv;
	int sock = socket(AF_QIPCRTR, SOCK_DGRAM, 0);

	if (sock < 0) {
		fprintf(stderr, "qrtr-probe: socket: %s\n", strerror(errno));
		return -1;
	}
	if (port == 0)
		port = 0x4000u + (uint32_t)getpid();
	memset(&local, 0, sizeof(local));
	local.sq_family = AF_QIPCRTR;
	/* The local node id is fixed by CONFIG_QRTR_NODE_ID; binding with 0 or
	 * the broadcast id is rejected with EINVAL on msm-4.14. */
	local.sq_node = QRTR_LOCAL_NODE;
	local.sq_port = port;
	if (bind(sock, (struct sockaddr *)&local, sizeof(local)) < 0) {
		/* Some 4.14 ports autobind on the first send instead. */
		fprintf(stderr, "qrtr-probe: bind port %u: %s (continuing)\n",
			port, strerror(errno));
	}
	tv.tv_sec = 0;
	tv.tv_usec = 100 * 1000;
	setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	return sock;
}

static int scan(uint32_t first, uint32_t last, int wait_ms)
{
	struct timeval tv = { wait_ms / 1000, (wait_ms % 1000) * 1000 };
	int sock = open_socket(0);
	int found = 0;
	uint32_t svc;

	if (sock < 0) {
		fprintf(stderr, "qrtr-probe: socket/bind: %s\n", strerror(errno));
		return 1;
	}
	setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	for (svc = first; svc <= last; svc++) {
		struct qrtr_ctrl_pkt reply;
		struct sockaddr_qrtr src;
		socklen_t slen = sizeof(src);

		if (send_ctrl(sock, QRTR_TYPE_NEW_LOOKUP, svc, 0, 0, 0) < 0)
			continue;
		while (recvfrom(sock, &reply, sizeof(reply), 0,
				(struct sockaddr *)&src, &slen) == sizeof(reply)) {
			if (reply.cmd != QRTR_TYPE_NEW_SERVER)
				continue;
			if (reply.server.service != svc || reply.server.port == 0)
				continue;
			printf("svc=0x%04x inst=0x%04x node=%u port=%u\n",
			       reply.server.service, reply.server.instance,
			       reply.server.node, reply.server.port);
			found++;
		}
		/* stop looking for this service */
		send_ctrl(sock, QRTR_TYPE_DEL_LOOKUP, svc, 0, 0, 0);
	}
	printf("scanned 0x%04x..0x%04x, %d server(s)\n", first, last, found);
	close(sock);
	return 0;
}

static int listen_announcements(int seconds)
{
	int sock = open_socket(0);
	struct timeval tv = { 1, 0 };
	time_t end;
	int count = 0;

	if (sock < 0) {
		fprintf(stderr, "qrtr-probe: socket/bind: %s\n", strerror(errno));
		return 1;
	}
	setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	/* Ask everyone to re-announce by looking up the whole space lazily. */
	printf("listening %d s\n", seconds);
	fflush(stdout);
	end = time(NULL) + seconds;
	while (time(NULL) < end) {
		struct qrtr_ctrl_pkt pkt;
		struct sockaddr_qrtr src;
		socklen_t slen = sizeof(src);
		ssize_t n = recvfrom(sock, &pkt, sizeof(pkt), 0,
				     (struct sockaddr *)&src, &slen);

		if (n < (ssize_t)sizeof(uint32_t))
			continue;
		printf("%s svc=0x%04x inst=0x%04x node=%u port=%u\n",
		       type_name(pkt.cmd), pkt.server.service,
		       pkt.server.instance, pkt.server.node, pkt.server.port);
		fflush(stdout);
		count++;
	}
	printf("saw %d message(s)\n", count);
	close(sock);
	return 0;
}

/* Which bind shape does this kernel accept? */
static int diag(void)
{
	static const uint32_t nodes[] = { 0, 1, QRTR_NODE_BCAST };
	int sock = socket(AF_QIPCRTR, SOCK_DGRAM, 0);
	unsigned i;

	printf("socket=%d errno=%s\n", sock, sock < 0 ? strerror(errno) : "ok");
	if (sock < 0)
		return 1;
	for (i = 0; i < sizeof(nodes) / sizeof(nodes[0]); i++) {
		struct sockaddr_qrtr local;
		uint32_t ports[] = { 0, 0x4100 + i };
		unsigned j;

		for (j = 0; j < 2; j++) {
			int s = socket(AF_QIPCRTR, SOCK_DGRAM, 0);
			int rc;

			memset(&local, 0, sizeof(local));
			local.sq_family = AF_QIPCRTR;
			local.sq_node = nodes[i];
			local.sq_port = ports[j];
			rc = bind(s, (struct sockaddr *)&local, sizeof(local));
			printf("bind node=%u port=%u -> rc=%d %s\n", nodes[i],
			       ports[j], rc, rc ? strerror(errno) : "ok");
			close(s);
		}
	}
	{
		struct sockaddr_qrtr dst;
		struct qrtr_ctrl_pkt pkt;
		ssize_t n;

		memset(&pkt, 0, sizeof(pkt));
		pkt.cmd = QRTR_TYPE_NEW_LOOKUP;
		pkt.server.service = 0x0300;
		memset(&dst, 0, sizeof(dst));
		dst.sq_family = AF_QIPCRTR;
		dst.sq_node = QRTR_NODE_BCAST;
		dst.sq_port = QRTR_PORT_CTRL;
		n = sendto(sock, &pkt, sizeof(pkt), 0, (struct sockaddr *)&dst,
			   sizeof(dst));
		printf("sendto ctrl -> %zd %s\n", n,
		       n < 0 ? strerror(errno) : "ok");
	}
	close(sock);
	return 0;
}

/* Look a service up and send it one QMI request, dumping whatever comes back. */
static int qmi(uint32_t svc, uint32_t inst, uint32_t msg_id, int wait_ms)
{
	struct timeval tv = { wait_ms / 1000, (wait_ms % 1000) * 1000 };
	unsigned char req[64];
	unsigned char reply[512];
	int sock = open_socket(0);
	int found = 0;

	if (sock < 0)
		return 1;
	setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	if (send_ctrl(sock, QRTR_TYPE_NEW_LOOKUP, svc, inst, 0, 0) < 0) {
		fprintf(stderr, "qrtr-probe: lookup send: %s\n", strerror(errno));
		return 1;
	}
	for (;;) {
		struct qrtr_ctrl_pkt pkt;
		struct sockaddr_qrtr src;
		socklen_t slen = sizeof(src);
		ssize_t n = recvfrom(sock, &pkt, sizeof(pkt), 0,
				     (struct sockaddr *)&src, &slen);
		struct sockaddr_qrtr dst;
		unsigned char type = 0x00;   /* request */
		uint16_t txn = 1;
		uint16_t len = 0;
		ssize_t r;
		int i;

		if (n < (ssize_t)sizeof(uint32_t))
			break;
		if (pkt.cmd != QRTR_TYPE_NEW_SERVER ||
		    pkt.server.service != svc || pkt.server.port == 0)
			continue;
		printf("server svc=0x%04x inst=0x%04x node=%u port=%u\n",
		       svc, pkt.server.instance, pkt.server.node, pkt.server.port);
		found++;
		/* QMI over QRTR: type(1) txn(2) msg_id(2) len(2) then TLVs */
		req[0] = type;
		req[1] = (unsigned char)(txn & 0xff);
		req[2] = (unsigned char)(txn >> 8);
		req[3] = (unsigned char)(msg_id & 0xff);
		req[4] = (unsigned char)(msg_id >> 8);
		req[5] = (unsigned char)(len & 0xff);
		req[6] = (unsigned char)(len >> 8);
		memset(&dst, 0, sizeof(dst));
		dst.sq_family = AF_QIPCRTR;
		dst.sq_node = pkt.server.node;
		dst.sq_port = pkt.server.port;
		if (sendto(sock, req, 7, 0, (struct sockaddr *)&dst,
			   sizeof(dst)) < 0) {
			printf("  sendto: %s\n", strerror(errno));
			continue;
		}
		r = recv(sock, reply, sizeof(reply), 0);
		if (r <= 0) {
			printf("  no reply (%s)\n", strerror(errno));
			continue;
		}
		printf("  reply %zd bytes:", r);
		for (i = 0; i < r && i < 48; i++)
			printf(" %02x", reply[i]);
		printf("\n");
	}
	if (!found)
		printf("no server for svc=0x%04x inst=0x%04x\n", svc, inst);
	close(sock);
	return 0;
}

/* Walk a message-id range on one service and report the ones it recognises. */
static int sweep(uint32_t svc, uint32_t inst, uint32_t first, uint32_t last,
		 int wait_ms)
{
	struct timeval tv = { wait_ms / 1000, (wait_ms % 1000) * 1000 };
	unsigned char reply[512];
	struct sockaddr_qrtr server;
	int sock = open_socket(0);
	uint32_t msg;

	if (sock < 0)
		return 1;
	setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	if (send_ctrl(sock, QRTR_TYPE_NEW_LOOKUP, svc, inst, 0, 0) < 0)
		return 1;
	{
		struct qrtr_ctrl_pkt pkt;
		struct sockaddr_qrtr src;
		socklen_t slen = sizeof(src);

		for (;;) {
			ssize_t n = recvfrom(sock, &pkt, sizeof(pkt), 0,
					     (struct sockaddr *)&src, &slen);

			if (n < (ssize_t)sizeof(uint32_t))
				return 1;
			if (pkt.cmd == QRTR_TYPE_NEW_SERVER &&
			    pkt.server.service == svc && pkt.server.port != 0) {
				memset(&server, 0, sizeof(server));
				server.sq_family = AF_QIPCRTR;
				server.sq_node = pkt.server.node;
				server.sq_port = pkt.server.port;
				printf("server svc=0x%04x inst=0x%04x node=%u "
				       "port=%u\n", svc, pkt.server.instance,
				       pkt.server.node, pkt.server.port);
				break;
			}
		}
	}
	for (msg = first; msg <= last; msg++) {
		unsigned char req[8];
		ssize_t r;
		unsigned result, error;

		req[0] = 0x00;
		req[1] = 0x01;
		req[2] = 0x00;
		req[3] = (unsigned char)(msg & 0xff);
		req[4] = (unsigned char)(msg >> 8);
		req[5] = 0;
		req[6] = 0;
		if (sendto(sock, req, 7, 0, (struct sockaddr *)&server,
			   sizeof(server)) < 0)
			continue;
		r = recv(sock, reply, sizeof(reply), 0);
		if (r < 14)
			continue;
		/* response: type(1) txn(2) msg(2) len(2), then TLV type 0x02
		 * whose 4-byte value is result(2) + error(2). */
		result = reply[10] | (reply[11] << 8);
		error = reply[12] | (reply[13] << 8);
		if (error != 0x0011)
			printf("msg=0x%04x result=%u error=0x%04x len=%d\n", msg,
			       result, error, (int)r);
	}
	printf("sweep done svc=0x%04x\n", svc);
	close(sock);
	return 0;
}


/* Send a registry protobuf at every message id and report the ids that answer
 * with something other than "invalid argument" (0x39), which marks the message
 * the registry service actually implements. */
static int reg_probe(uint32_t svc, uint32_t inst, uint32_t first, uint32_t last,
		     const char *name, int wait_ms, int raw)
{
	unsigned char payload[128];
	unsigned char frame[256];
	unsigned char reply[512];
	struct timeval tv = { wait_ms / 1000, (wait_ms % 1000) * 1000 };
	struct sockaddr_qrtr server;
	int sock = open_socket(0);
	size_t n_name = strlen(name);
	size_t n_item, n_data, n_frame;
	uint32_t msg;

	if (sock < 0)
		return 1;
	setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	if (send_ctrl(sock, QRTR_TYPE_NEW_LOOKUP, svc, inst, 0, 0) < 0)
		return 1;
	{
		struct qrtr_ctrl_pkt pkt;
		struct sockaddr_qrtr src;
		socklen_t slen = sizeof(src);

		for (;;) {
			ssize_t n = recvfrom(sock, &pkt, sizeof(pkt), 0,
					     (struct sockaddr *)&src, &slen);

			if (n < (ssize_t)sizeof(uint32_t))
				return 1;
			if (pkt.cmd == QRTR_TYPE_NEW_SERVER && pkt.server.service == svc &&
			    pkt.server.port != 0) {
				memset(&server, 0, sizeof(server));
				server.sq_family = AF_QIPCRTR;
				server.sq_node = pkt.server.node;
				server.sq_port = pkt.server.port;
				printf("server svc=0x%04x node=%u port=%u\n", svc,
				       server.sq_node, server.sq_port);
				break;
			}
		}
	}

	/* item { name = 1 } then sns_registry_data { items = 3 } */
	payload[0] = 0x0a;
	payload[1] = (unsigned char)n_name;
	memcpy(payload + 2, name, n_name);
	n_item = 2 + n_name;
	payload[n_item] = 0x1a;
	payload[n_item + 1] = (unsigned char)n_item;
	memcpy(payload + n_item + 2, payload, n_item);
	n_data = 2 * n_item + 2;

	for (msg = first; msg <= last; msg++) {
		size_t tlv_len = n_data + 2;
		ssize_t r;
		unsigned result, error;

		frame[0] = 0x00;
		frame[1] = 0x01;
		frame[2] = 0x00;
		frame[3] = (unsigned char)(msg & 0xff);
		frame[4] = (unsigned char)(msg >> 8);
		frame[5] = (unsigned char)((3 + tlv_len) & 0xff);
		frame[6] = (unsigned char)((3 + tlv_len) >> 8);
		frame[7] = 0x01;
		frame[8] = (unsigned char)(tlv_len & 0xff);
		frame[9] = (unsigned char)(tlv_len >> 8);
		if (raw) {
			memcpy(frame + 10, payload, n_data);
			n_frame = 10 + n_data;
		} else {
			frame[10] = (unsigned char)(n_data & 0xff);
			frame[11] = (unsigned char)(n_data >> 8);
			memcpy(frame + 12, payload, n_data);
			n_frame = 12 + n_data;
		}
		if (sendto(sock, frame, n_frame, 0, (struct sockaddr *)&server,
			   sizeof(server)) < 0)
			continue;
		r = recv(sock, reply, sizeof(reply), 0);
		if (r < 14)
			continue;
		result = reply[10] | (reply[11] << 8);
		error = reply[12] | (reply[13] << 8);
		if (error != 0x0039)
			printf("msg=0x%04x result=%u error=0x%04x len=%d\n", msg,
			       result, error, (int)r);
	}
	printf("reg probe done svc=0x%04x\n", svc);
	close(sock);
	return 0;
}


/* Send our standard SSC envelope (suid lookup for a data type) at a given
 * message id of any service, to see whether that service speaks it. */
static int env_probe(uint32_t svc, uint32_t inst, uint32_t msg, const char *data_type,
		     int wait_ms)
{
	unsigned char env[256];
	unsigned char frame[320];
	unsigned char reply[512];
	struct timeval tv = { wait_ms / 1000, (wait_ms % 1000) * 1000 };
	struct sockaddr_qrtr server;
	int sock = open_socket(0);
	size_t n_type = strlen(data_type), n_env = 0, tlv_len, n_frame;
	ssize_t r;
	unsigned result, error;

	if (sock < 0)
		return 1;
	setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	if (send_ctrl(sock, QRTR_TYPE_NEW_LOOKUP, svc, inst, 0, 0) < 0)
		return 1;
	{
		struct qrtr_ctrl_pkt pkt;
		struct sockaddr_qrtr src;
		socklen_t slen = sizeof(src);

		for (;;) {
			ssize_t n = recvfrom(sock, &pkt, sizeof(pkt), 0,
					     (struct sockaddr *)&src, &slen);

			if (n < (ssize_t)sizeof(uint32_t))
				return 1;
			if (pkt.cmd == QRTR_TYPE_NEW_SERVER && pkt.server.service == svc &&
			    pkt.server.port != 0) {
				memset(&server, 0, sizeof(server));
				server.sq_family = AF_QIPCRTR;
				server.sq_node = pkt.server.node;
				server.sq_port = pkt.server.port;
				printf("server svc=0x%04x node=%u port=%u\n", svc,
				       server.sq_node, server.sq_port);
				break;
			}
		}
	}

	/* uid { low = 0xABAB.., high = 0xABAB.. } */
	env[n_env++] = 0x0a;
	env[n_env++] = 0x12;
	env[n_env++] = 0x09;
	memset(env + n_env, 0xab, 8);
	n_env += 8;
	env[n_env++] = 0x11;
	memset(env + n_env, 0xab, 8);
	n_env += 8;
	/* msg_id = 512 (suid request) */
	env[n_env++] = 0x15;
	env[n_env++] = 0x00;
	env[n_env++] = 0x02;
	env[n_env++] = 0x00;
	env[n_env++] = 0x00;
	/* config { processor = 1 } */
	env[n_env++] = 0x1a;
	env[n_env++] = 0x02;
	env[n_env++] = 0x08;
	env[n_env++] = 0x01;
	/* request { msg = SscSuidRequest{ data_type } } */
	env[n_env++] = 0x22;
	env[n_env++] = (unsigned char)(3 + n_type);
	env[n_env++] = 0x12;
	env[n_env++] = (unsigned char)(2 + n_type);
	env[n_env++] = 0x0a;
	env[n_env++] = (unsigned char)n_type;
	memcpy(env + n_env, data_type, n_type);
	n_env += n_type;

	tlv_len = n_env + 2;
	frame[0] = 0x00;
	frame[1] = 0x01;
	frame[2] = 0x00;
	frame[3] = (unsigned char)(msg & 0xff);
	frame[4] = (unsigned char)(msg >> 8);
	frame[5] = (unsigned char)((3 + tlv_len) & 0xff);
	frame[6] = (unsigned char)((3 + tlv_len) >> 8);
	frame[7] = 0x01;
	frame[8] = (unsigned char)(tlv_len & 0xff);
	frame[9] = (unsigned char)(tlv_len >> 8);
	frame[10] = (unsigned char)(n_env & 0xff);
	frame[11] = (unsigned char)(n_env >> 8);
	memcpy(frame + 12, env, n_env);
	n_frame = 12 + n_env;
	if (sendto(sock, frame, n_frame, 0, (struct sockaddr *)&server, sizeof(server)) < 0) {
		printf("send failed\n");
		return 1;
	}
	r = recv(sock, reply, sizeof(reply), 0);
	if (r < 14) {
		printf("no reply\n");
		return 0;
	}
	result = reply[10] | (reply[11] << 8);
	error = reply[12] | (reply[13] << 8);
	printf("reply %zd bytes result=%u error=0x%04x\n", r, result, error);
	close(sock);
	return 0;
}

int main(int argc, char **argv)
{
	uint32_t first = 1, last = 0x0400;
	int wait_ms = 60;

	if (argc >= 2 && !strcmp(argv[1], "--diag"))
		return diag();
	if (argc >= 5 && !strcmp(argv[1], "--env"))
		return env_probe((uint32_t)strtoul(argv[2], NULL, 0),
				 (uint32_t)strtoul(argv[3], NULL, 0),
				 (uint32_t)strtoul(argv[4], NULL, 0),
				 argc >= 6 ? argv[5] : "registry",
				 argc >= 7 ? atoi(argv[6]) : 400);
	if ((argc >= 6 && !strcmp(argv[1], "--reg")) ||
	    (argc >= 6 && !strcmp(argv[1], "--regn")))
		return reg_probe((uint32_t)strtoul(argv[2], NULL, 0),
				 (uint32_t)strtoul(argv[3], NULL, 0),
				 (uint32_t)strtoul(argv[4], NULL, 0),
				 (uint32_t)strtoul(argv[5], NULL, 0),
				 argc >= 7 ? argv[6] : "sensor/accel",
				 argc >= 8 ? atoi(argv[7]) : 200,
				 !strcmp(argv[1], "--regn"));
	if (argc >= 5 && !strcmp(argv[1], "--sweep"))
		return sweep((uint32_t)strtoul(argv[2], NULL, 0),
			     (uint32_t)strtoul(argv[3], NULL, 0),
			     (uint32_t)strtoul(argv[4], NULL, 0),
			     (uint32_t)strtoul(argv[5], NULL, 0),
			     argc >= 7 ? atoi(argv[6]) : 150);
	if (argc >= 3 && !strcmp(argv[1], "--qmi"))
		return qmi((uint32_t)strtoul(argv[2], NULL, 0),
			   argc >= 4 ? (uint32_t)strtoul(argv[3], NULL, 0) : 0,
			   argc >= 5 ? (uint32_t)strtoul(argv[4], NULL, 0) : 0x0021,
			   argc >= 6 ? atoi(argv[5]) : 400);
	if (argc >= 2 && !strcmp(argv[1], "--listen"))
		return listen_announcements(argc >= 3 ? atoi(argv[2]) : 10);
	if (argc >= 2)
		first = (uint32_t)strtoul(argv[1], NULL, 0);
	if (argc >= 3)
		last = (uint32_t)strtoul(argv[2], NULL, 0);
	if (argc >= 4)
		wait_ms = atoi(argv[3]);
	return scan(first, last, wait_ms);
}
