/*
 * Minimal QRTR name service for downstream kernels (msm-4.14) that lack the
 * in-kernel nameserver.
 *
 * Binds the QRTR control port, tracks NEW_SERVER announcements from local
 * clients and remote processors (modem firmware), answers NEW_LOOKUP requests
 * and relays service announcements between the local node and remote nodes.
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#ifndef AF_QIPCRTR
#define AF_QIPCRTR 42
#endif
#define QRTR_PORT_CTRL	0xfffffffeu
#define QRTR_NODE_BCAST	0xffffffffu

struct sockaddr_qrtr {
	unsigned short sq_family;
	uint32_t sq_node;
	uint32_t sq_port;
};

#define QRTR_TYPE_HELLO		2
#define QRTR_TYPE_BYE		3
#define QRTR_TYPE_NEW_SERVER	4
#define QRTR_TYPE_DEL_SERVER	5
#define QRTR_TYPE_DEL_CLIENT	6
#define QRTR_TYPE_NEW_LOOKUP	10
#define QRTR_TYPE_DEL_LOOKUP	11
#define QRTR_TYPE_DEL_PROC	13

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
		struct {
			uint32_t rsvd;
			uint32_t node;
			uint32_t port;
		} proc;
	};
} __attribute__((packed));

#define MAX_SERVERS 256
#define MAX_LOOKUPS 256
#define MAX_REMOTES 16

static struct {
	uint32_t service, instance, node, port;
} servers[MAX_SERVERS];
static int n_servers;

static struct {
	uint32_t service, instance, node, port;
} lookups[MAX_LOOKUPS];
static int n_lookups;

static uint32_t remotes[MAX_REMOTES];
static int n_remotes;

static uint32_t local_nid;
static int ns_sock;

static const char *type_name(uint32_t t)
{
	switch (t) {
	case QRTR_TYPE_HELLO: return "HELLO";
	case QRTR_TYPE_BYE: return "BYE";
	case QRTR_TYPE_NEW_SERVER: return "NEW_SERVER";
	case QRTR_TYPE_DEL_SERVER: return "DEL_SERVER";
	case QRTR_TYPE_DEL_CLIENT: return "DEL_CLIENT";
	case QRTR_TYPE_NEW_LOOKUP: return "NEW_LOOKUP";
	case QRTR_TYPE_DEL_LOOKUP: return "DEL_LOOKUP";
	case QRTR_TYPE_DEL_PROC: return "DEL_PROC";
	default: return "?";
	}
}

static int send_ctrl(uint32_t type, uint32_t dnode, uint32_t dport,
		     uint32_t service, uint32_t instance,
		     uint32_t snode, uint32_t sport)
{
	struct sockaddr_qrtr dst = { AF_QIPCRTR, dnode, dport };
	struct qrtr_ctrl_pkt pkt;

	memset(&pkt, 0, sizeof(pkt));
	pkt.cmd = type;
	pkt.server.service = service;
	pkt.server.instance = instance;
	pkt.server.node = snode;
	pkt.server.port = sport;

	return sendto(ns_sock, &pkt, sizeof(pkt), 0,
		      (struct sockaddr *)&dst, sizeof(dst));
}

static void note_remote(uint32_t node)
{
	int i;

	if (node == local_nid || node == QRTR_NODE_BCAST)
		return;
	for (i = 0; i < n_remotes; i++)
		if (remotes[i] == node)
			return;
	if (n_remotes < MAX_REMOTES)
		remotes[n_remotes++] = node;
}

static void forget_remote(uint32_t node)
{
	int i;

	for (i = 0; i < n_remotes; i++) {
		if (remotes[i] != node)
			continue;
		remotes[i] = remotes[--n_remotes];
		return;
	}
}

static void relay(uint32_t type, uint32_t service, uint32_t instance,
		  uint32_t node, uint32_t port)
{
	int i, sent_bcast = 0;

	for (i = 0; i < n_remotes; i++) {
		fprintf(stderr, "  relay %s svc=%u node=%u port=%u -> node %u\n",
			type_name(type), service, node, port, remotes[i]);
		send_ctrl(type, remotes[i], QRTR_PORT_CTRL,
			  service, instance, node, port);
		if (remotes[i] == QRTR_NODE_BCAST)
			sent_bcast = 1;
	}
	/* Remote processors that have not sent HELLO yet still need to see
	 * wildcard lookups (e.g. QMI CCI discovering ADSP's svc=400). */
	if (!sent_bcast) {
		fprintf(stderr, "  relay %s svc=%u node=%u port=%u -> bcast\n",
			type_name(type), service, node, port);
		send_ctrl(type, QRTR_NODE_BCAST, QRTR_PORT_CTRL,
			  service, instance, node, port);
	}
}

/* QRTR instance field is version in low byte, instance in high byte.
 * QMI CCI sends wildcard NEW_LOOKUP (service=0 and/or instance=0) to
 * enumerate services; those must match every registered server, otherwise
 * notifier_init() never learns about ADSP's svc=400 (SNS_CLIENT_SVC).
 */
static int svc_matches(uint32_t s_service, uint32_t s_instance,
		       uint32_t l_service, uint32_t l_instance)
{
	uint32_t l_ver, l_ins, s_ver, s_ins;

	if (l_service && s_service != l_service)
		return 0;
	if (l_instance == 0 || l_instance == 0xffffffffu)
		return 1;
	l_ver = l_instance & 0xff;
	l_ins = (l_instance >> 8) & 0xff;
	s_ver = s_instance & 0xff;
	s_ins = (s_instance >> 8) & 0xff;
	if (l_ver != 0 && l_ver != 0xff && l_ver != s_ver)
		return 0;
	if (l_ins != 0 && l_ins != 0xff && l_ins != s_ins)
		return 0;
	return 1;
}

static void notify_lookups(uint32_t service, uint32_t instance,
			   uint32_t node, uint32_t port)
{
	int i;

	for (i = 0; i < n_lookups; i++) {
		if (!svc_matches(service, instance,
				 lookups[i].service, lookups[i].instance))
			continue;
		fprintf(stderr, "  notify lookup node=%u port=%u\n",
			lookups[i].node, lookups[i].port);
		send_ctrl(QRTR_TYPE_NEW_SERVER,
			  lookups[i].node, lookups[i].port,
			  service, instance, node, port);
	}
}

static void handle_new_lookup(struct qrtr_ctrl_pkt *pkt,
			      struct sockaddr_qrtr *src)
{
	uint32_t service = pkt->server.service;
	uint32_t instance = pkt->server.instance;
	int i, li = -1;

	for (i = 0; i < n_lookups; i++) {
		if (lookups[i].node == src->sq_node &&
		    lookups[i].port == src->sq_port &&
		    lookups[i].service == service) {
			li = i;
			break;
		}
	}
	if (li < 0) {
		if (n_lookups >= MAX_LOOKUPS)
			return;
		li = n_lookups++;
	}
	lookups[li].node = src->sq_node;
	lookups[li].port = src->sq_port;
	lookups[li].service = service;
	lookups[li].instance = instance;

	fprintf(stderr, "lookup svc=%u inst=%u from node=%u port=%u\n",
		service, instance, src->sq_node, src->sq_port);

	for (i = 0; i < n_servers; i++) {
		if (!svc_matches(servers[i].service, servers[i].instance,
				 service, instance))
			continue;
		fprintf(stderr, "  -> reply server svc=%u inst=%u node=%u port=%u\n",
			servers[i].service, servers[i].instance,
			servers[i].node, servers[i].port);
		send_ctrl(QRTR_TYPE_NEW_SERVER,
			  src->sq_node, src->sq_port,
			  servers[i].service, servers[i].instance,
			  servers[i].node, servers[i].port);
	}

	/*
	 * Linux QRTR name service terminates a NEW_LOOKUP reply burst with an
	 * all-zero NEW_SERVER packet (service=instance=node=port=0).  QMI CCI's
	 * synchronous lookup loop blocks in recvfrom() until it sees it.
	 */
	send_ctrl(QRTR_TYPE_NEW_SERVER, src->sq_node, src->sq_port, 0, 0, 0, 0);

	/* Remote processors may answer lookups for their own services */
	if (src->sq_node == local_nid)
		relay(QRTR_TYPE_NEW_LOOKUP, service, instance, 0, 0);
}

static void handle_del_lookup(struct qrtr_ctrl_pkt *pkt,
			      struct sockaddr_qrtr *src)
{
	uint32_t service = pkt->server.service;
	int i;

	for (i = 0; i < n_lookups; i++) {
		if (lookups[i].node == src->sq_node &&
		    lookups[i].port == src->sq_port &&
		    lookups[i].service == service) {
			lookups[i] = lookups[--n_lookups];
			break;
		}
	}
	if (src->sq_node == local_nid)
		relay(QRTR_TYPE_DEL_LOOKUP, service, pkt->server.instance, 0, 0);
}

static void handle_new_server(struct qrtr_ctrl_pkt *pkt,
			      struct sockaddr_qrtr *src)
{
	uint32_t service = pkt->server.service;
	uint32_t instance = pkt->server.instance;
	uint32_t node = pkt->server.node;
	uint32_t port = pkt->server.port;
	int i, local = (src->sq_node == local_nid);

	/* Ignore lookup-terminator packets relayed back from remote NS replies. */
	if (!local && service == 0 && instance == 0)
		return;

	/*
	 * Local clients (libqrtr) leave node/port zeroed; the sender's
	 * address carries the real service port.
	 */
	if (local || (node == 0 && port == 0)) {
		node = src->sq_node;
		port = src->sq_port;
	}

	fprintf(stderr, "server svc=%u inst=%u node=%u port=%u\n",
		service, instance, node, port);

	for (i = 0; i < n_servers; i++) {
		if (servers[i].service == service &&
		    servers[i].instance == instance &&
		    servers[i].node == node &&
		    servers[i].port == port)
			return;
	}
	if (n_servers < MAX_SERVERS) {
		servers[n_servers].service = service;
		servers[n_servers].instance = instance;
		servers[n_servers].node = node;
		servers[n_servers].port = port;
		n_servers++;
	}

	notify_lookups(service, instance, node, port);

	/* Kernel only relays control packets between remote nodes */
	if (local)
		relay(QRTR_TYPE_NEW_SERVER, service, instance, node, port);
}

static void handle_del_server(struct qrtr_ctrl_pkt *pkt,
			      struct sockaddr_qrtr *src)
{
	uint32_t node = pkt->server.node;
	uint32_t port = pkt->server.port;
	int i, local = (src->sq_node == local_nid);

	if (local || (node == 0 && port == 0)) {
		node = src->sq_node;
		port = src->sq_port;
	}

	for (i = 0; i < n_servers; i++) {
		if (servers[i].node != node || servers[i].port != port)
			continue;
		servers[i] = servers[--n_servers];
		i--;
	}
	for (i = 0; i < n_lookups; i++)
		send_ctrl(QRTR_TYPE_DEL_SERVER, lookups[i].node,
			  lookups[i].port, 0, 0, node, port);
	if (local)
		relay(QRTR_TYPE_DEL_SERVER, 0, 0, node, port);
}

static void handle_bye(uint32_t node)
{
	int i;

	fprintf(stderr, "node %u said bye\n", node);
	forget_remote(node);
	for (i = 0; i < n_servers; i++) {
		if (servers[i].node != node)
			continue;
		servers[i] = servers[--n_servers];
		i--;
	}
	for (i = 0; i < n_lookups; i++) {
		if (lookups[i].node != node)
			continue;
		lookups[i] = lookups[--n_lookups];
		i--;
	}
}

static void handle_hello(struct sockaddr_qrtr *src)
{
	int i;

	note_remote(src->sq_node);
	fprintf(stderr, "hello from node %u, announcing %d servers\n",
		src->sq_node, n_servers);
	for (i = 0; i < n_servers; i++)
		send_ctrl(QRTR_TYPE_NEW_SERVER, src->sq_node, QRTR_PORT_CTRL,
			  servers[i].service, servers[i].instance,
			  servers[i].node, servers[i].port);
}

int main(void)
{
	struct sockaddr_qrtr local, addr;
	unsigned char buf[512];
	socklen_t sl;

	ns_sock = socket(AF_QIPCRTR, SOCK_DGRAM, 0);
	if (ns_sock < 0) {
		perror("socket");
		return 1;
	}

	memset(&local, 0, sizeof(local));
	sl = sizeof(local);
	if (getsockname(ns_sock, (struct sockaddr *)&local, &sl) < 0) {
		perror("getsockname");
		return 1;
	}
	local_nid = local.sq_node;

	addr.sq_family = AF_QIPCRTR;
	addr.sq_node = local_nid;
	addr.sq_port = QRTR_PORT_CTRL;
	if (bind(ns_sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		perror("bind ctrl");
		return 1;
	}
	fprintf(stderr, "qrtr-ns up on node %u port 0x%x\n",
		local_nid, QRTR_PORT_CTRL);
	/* Query remote processors for their services at startup. */
	{
		struct qrtr_ctrl_pkt hello;
		struct sockaddr_qrtr bcast = {
			AF_QIPCRTR, QRTR_NODE_BCAST, QRTR_PORT_CTRL
		};
		memset(&hello, 0, sizeof(hello));
		hello.cmd = QRTR_TYPE_HELLO;
		sendto(ns_sock, &hello, sizeof(hello), 0,
		       (struct sockaddr *)&bcast, sizeof(bcast));
	}
	fflush(stderr);

	for (;;) {
		struct qrtr_ctrl_pkt *pkt = (struct qrtr_ctrl_pkt *)buf;
		struct sockaddr_qrtr src;
		socklen_t srclen = sizeof(src);
		ssize_t n;

		n = recvfrom(ns_sock, buf, sizeof(buf), 0,
			     (struct sockaddr *)&src, &srclen);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			perror("recvfrom");
			continue;
		}
		if (n < 4)
			continue;

		if (src.sq_node != local_nid)
			note_remote(src.sq_node);

		switch (pkt->cmd) {
		case QRTR_TYPE_NEW_LOOKUP:
			handle_new_lookup(pkt, &src);
			break;
		case QRTR_TYPE_DEL_LOOKUP:
			handle_del_lookup(pkt, &src);
			break;
		case QRTR_TYPE_NEW_SERVER:
			handle_new_server(pkt, &src);
			break;
		case QRTR_TYPE_DEL_SERVER:
			handle_del_server(pkt, &src);
			break;
		case QRTR_TYPE_HELLO:
			handle_hello(&src);
			break;
		case QRTR_TYPE_BYE:
			handle_bye(pkt->client.node);
			break;
		case QRTR_TYPE_DEL_PROC:
			handle_bye(pkt->proc.node);
			break;
		case QRTR_TYPE_DEL_CLIENT:
			for (int i = 0; i < n_lookups; i++) {
				if (lookups[i].node == pkt->client.node &&
				    lookups[i].port == pkt->client.port) {
					lookups[i] = lookups[--n_lookups];
					break;
				}
			}
			break;
		default:
			fprintf(stderr, "ctrl %s(%u) from node=%u port=%u\n",
				type_name(pkt->cmd), pkt->cmd,
				src.sq_node, src.sq_port);
			break;
		}
		fflush(stderr);
	}

	return 0;
}
